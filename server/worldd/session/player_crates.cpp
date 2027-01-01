// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_crates.cpp
//
//  PlayerSession side of ground crates, personal storage crates, and crowbar break-open:
//    - General_DropCrate -> async atomic DropWorldCrate -> clear Equipment slot 53
//      (MoveSpeedMult 1.0, CurrentEffects delete, AppearanceIDs) + spawn AAoCCargoActor
//    - ServerInteractWithInteractableComponent on ActorKind::Crate:
//        * !bCracked && zone == 0 -> 1.0 s pickup channel -> atomic PickupWorldCrate -> slot 53
//        * !bCracked && zone == 1 -> post-10s-lock crowbar check (slot 41) -> 10.0 s channel
//          -> atomic CrackWorldCrate -> Combatant flag (non-dropper) -> scaled loot pile -> open loot
//        * bCracked && zone == 0 -> open cracked crate LootStorage
//    - Personal storage crates (out of combat near Storage Clerk or Crate Packing station):
//        * ServerFetchCrateData (#506) -> ClientReceiveCrateData (#220)
//        * ServerPackCrate      (#729) -> atomic PackPersonalCrate   -> ClientNotifyCratePackingResult (#184)
//        * ServerUnpackCrate    (#1001)-> atomic UnpackPersonalCrate -> ClientNotifyCrateUnpackingResult (#185)
//          (refuses bInCaravan == true until Caravans)
//    - Logout/relog persistence barrier and orphan settlement on disconnect
// ============================================================================
#include "session/player_session.h"

#include "combat/rewards.h"
#include "content/content_db.h"
#include "crafting/rules.h"
#include "crafting/station.h"
#include "items/inventory.h"
#include "items/resource_grid.h"
#include "items/stack_rules.h"
#include "protocol/repl/crate_rpc.h"
#include "session/pile_ground.h"
#include "session/player_session_util.h"
#include "session/player_world.h"
#include "stats/gear.h"
#include "vendor/crate_pricing.h"
#include "vendor/town_shops.h"
#include "warehouse/warehouse.h"
#include "world/ground_crates.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

constexpr uint32_t kCrateChannelFlags = 6u;
constexpr uint32_t kCrateChannelOverFlags = 0x106u;
constexpr int64_t  kStorageClerkDialogueRoot = 6064634349883575708ll;
constexpr size_t   kMaxPersonalCrateItems = 120;

repl::ChannelingData crate_channeling_start(const FIntrepidNetworkGUID& target) {
    repl::ChannelingData d;
    d.target = target;
    d.flags = kCrateChannelFlags;
    d.active = false;
    d.start_time = 0.0;
    d.timed = false;
    return d;
}

repl::ChannelingData crate_channeling_over(const FIntrepidNetworkGUID& target) {
    repl::ChannelingData d;
    d.target = target;
    d.flags = kCrateChannelOverFlags;
    d.active = false;
    d.start_time = 0.0;
    d.timed = false;
    return d;
}

bool is_bag_writing_kind(world::CrateJobKind kind) {
    return kind == world::CrateJobKind::Drop ||
           kind == world::CrateJobKind::Pickup ||
           kind == world::CrateJobKind::PackPersonal ||
           kind == world::CrateJobKind::UnpackPersonal;
}

const char* crate_job_kind_name(world::CrateJobKind kind) {
    switch (kind) {
        case world::CrateJobKind::Drop: return "drop";
        case world::CrateJobKind::Pickup: return "pickup";
        case world::CrateJobKind::FetchPersonal: return "fetch_personal";
        case world::CrateJobKind::PackPersonal: return "pack_personal";
        case world::CrateJobKind::UnpackPersonal: return "unpack_personal";
        case world::CrateJobKind::Crack: return "crack";
        case world::CrateJobKind::Expire: return "expire";
        case world::CrateJobKind::Reload: return "reload";
    }
    return "crate_op";
}

repl::GuidValue cracked_loot_guid(uint64_t actor_id, size_t slot) {
    uint64_t s = actor_id * 0x9E3779B97F4A7C15ull + slot * 0xBF58476D1CE4E5B9ull + 0xC2B2AE3D27D4EB4Full;
    const auto next = [&s]() {
        s += 0x9E3779B97F4A7C15ull;
        uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    };
    repl::GuidValue g;
    const uint64_t a = next(), b = next();
    g.a = static_cast<uint32_t>(a);
    g.b = static_cast<uint32_t>(a >> 32);
    g.c = static_cast<uint32_t>(b);
    g.d = static_cast<uint32_t>(b >> 32) | 1u;
    return g;
}

/// Attempts to place as much of `item` (with `remaining` units left) as fits into warehouse container `spec`.
/// Tops up matching stacks first, then allocates free slots/grid cells. Updates `trial_wh`, `steps`, `used_guids`, and `remaining`.
void add_into_warehouse_spec(warehouse::Storage& trial_wh,
                             const warehouse::Spec& spec,
                             const svc::InventoryItem& proto_item,
                             const items::ItemInfo& info,
                             const items::ItemCatalog& catalog,
                             const std::function<std::string()>& mint_guid,
                             std::vector<warehouse::Step>& steps,
                             int32_t& remaining) {
    if (remaining <= 0) return;
    const int32_t limit = warehouse::stack_limit(spec, info);
    // 1. Top up existing compatible stacks in slot order.
    const std::vector<svc::InventoryItem> existing = trial_wh.items_of(spec.key);
    for (const svc::InventoryItem& cur : existing) {
        if (remaining <= 0) break;
        if (!items::stacks_with(proto_item, cur, info.rarity)) continue;
        const int32_t room = limit > cur.quantity ? limit - cur.quantity : 0;
        if (room <= 0) continue;
        const int32_t take = std::min(remaining, room);
        svc::InventoryItem merged = cur;
        merged.quantity = cur.quantity + take;
        trial_wh.put(spec.key, cur.slot, merged);

        warehouse::Step step;
        step.type = repl::StorageEventType::Add;
        step.in_warehouse = true;
        step.key = spec.key;
        step.slot = cur.slot;
        step.item = cur;
        step.item.quantity = take;
        step.count = 0;
        steps.push_back(std::move(step));
        remaining -= take;
    }

    // 2. Place remaining units into free slots / grid cells.
    while (remaining > 0) {
        int free_slot = -1;
        if (spec.grid()) {
            const items::ResourceGrid grid(spec.columns, spec.rows, false);
            const std::vector<bool> cells = warehouse::detail::covered(spec, trial_wh, grid, catalog);
            free_slot = grid.place(info.inv_w, info.inv_h, cells);
        } else {
            for (int s = 0; s < spec.slots; ++s) {
                if (!trial_wh.at(spec.key, s)) {
                    free_slot = s;
                    break;
                }
            }
        }
        if (free_slot < 0) break;
        const int32_t take = std::min(remaining, limit);
        svc::InventoryItem placed = proto_item;
        placed.container = svc::ItemContainer::Backpack;
        placed.slot = free_slot;
        placed.quantity = take;
        placed.instance_guid = mint_guid();
        trial_wh.put(spec.key, free_slot, placed);

        warehouse::Step step;
        step.type = repl::StorageEventType::Add;
        step.in_warehouse = true;
        step.key = spec.key;
        step.slot = free_slot;
        step.item = placed;
        step.count = 0;
        steps.push_back(std::move(step));
        remaining -= take;
    }
}

}  // namespace

bool PlayerSession::crate_op_pending() const {
    return crate_pending_.has_value() || crate_left_in_flight_ || crate_undecided_;
}

bool PlayerSession::bags_commit_pending() const {
    return trade_commit_pending() || trade_undecided_ || crate_op_pending() || guild_war_declare_pending();
}

bool PlayerSession::world_bags_saving() const {
    return world_ && (world_->trade_saving(character_id_) || world_->crate_saving(character_id_) || world_->guild_war_saving(character_id_));
}

const char* PlayerSession::bags_commit_refusal() const {
    if (trade_commit_pending() || trade_undecided_ || (world_ && world_->trade_saving(character_id_))) {
        return "a player trade commit is in progress";
    }
    if (guild_war_declare_pending() || (world_ && world_->guild_war_saving(character_id_))) {
        return "a guild war declaration is in progress";
    }
    return "a ground crate commit is in progress";
}

const char* PlayerSession::bags_committing_reason() const {
    if (trade_commit_pending() || trade_undecided_ || (world_ && world_->trade_saving(character_id_))) {
        return "a player trade is committing";
    }
    if (guild_war_declare_pending() || (world_ && world_->guild_war_saving(character_id_))) {
        return "a guild war declaration is committing";
    }
    return "a ground crate is committing";
}

bool PlayerSession::bags_drifted_since(const svc::CrateBagsSnapshot& before) const {
    return inventory_.items() != before.items ||
           wallet_.entries() != before.wallet ||
           jobs_ != before.jobs ||
           taught_ != before.known_recipes ||
           wh_storage_.rows() != before.warehouse;
}

bool PlayerSession::crate_defers_hand_over(const char* why, bool periodic) {
    (void)why;
    (void)periodic;
    if (crate_undecided_) return true;
    if (crate_op_pending()) {
        crate_bag_held_ = true;
        inventory_dirty_ = true;
        return true;
    }
    return false;
}

int64_t PlayerSession::crate_now_ms() const {
    if (world_ && world_->has_wall_clock_for_test()) return world_->wall_now_ms();
    return wall_ms();
}

double PlayerSession::crowbar_loot_percent() const {
    const svc::InventoryItem* crowbar = inventory_.at(svc::ItemContainer::Equipment, items::equip::Crowbar);
    if (!crowbar) return 0.0;
    const double q = static_cast<double>(std::clamp(crowbar->quality, items::kMinQuality, items::kMaxQuality));
    const stats::GearCatalog* gear_cat = world_ ? world_->stat_context().gear : nullptr;
    if (gear_cat) {
        if (const stats::ItemGear* gear = gear_cat->item(crowbar->item_record_id)) {
            double pct = 0.0;
            for (const stats::BlockStat& s : gear->stats) {
                if (s.stat == world::kStatCrowbarCrateLootPercent) {
                    pct += gear->stat_at(s, q, /*round_half_up=*/false);
                }
            }
            if (pct > 0.0) return pct;
        }
    }
    if (const content::ContentDb* db = world_ ? world_->content() : nullptr) {
        std::string err;
        if (const auto gear = db->item_gear(crowbar->item_record_id, err)) {
            double pct = 0.0;
            for (const stats::BlockStat& s : gear->stats) {
                if (s.stat == world::kStatCrowbarCrateLootPercent) {
                    pct += gear->stat_at(s, q, /*round_half_up=*/false);
                }
            }
            if (pct > 0.0) return pct;
        }
    }
    return 0.0;
}

bool PlayerSession::can_use_personal_crate_station(std::string& why) const {
    if (dead_) {
        why = "character is dead";
        return false;
    }
    if (mounted()) {
        why = "character is mounted";
        return false;
    }
    if (combat_flag_ || (stats_ && stats_->in_combat())) {
        why = "character is in combat";
        return false;
    }
    if (!registry_ || !view_) {
        why = "world has no actors";
        return false;
    }
    const GoodPosition at = checker_.good();
    const auto dist_sq_3d = [&](const world::WorldActor& a) {
        const double dx = a.x - at.x, dy = a.y - at.y, dz = a.z - at.z;
        return dx * dx + dy * dy + dz * dz;
    };
    // 1. Open storage clerk window within 12 m.
    if (wh_open_ && wh_clerk_ != 0) {
        if (const world::WorldActor* clerk = registry_->find(wh_clerk_)) {
            if (dist_sq_3d(*clerk) < vendor::kShopRangeCm * vendor::kShopRangeCm) return true;
        }
    }
    // 2. Any nearby awake Storage Clerk NPC (< 12 m) or Crate Packing station (< 7 m).
    std::vector<uint64_t> nearby;
    registry_->query(at.x, at.y, vendor::kShopRangeCm, nearby);
    const content::CraftStationData* sd = world_ ? world_->station_data() : nullptr;
    for (const uint64_t id : nearby) {
        if (view_->state_of(id) != world::ClientState::Awake) continue;
        const world::WorldActor* a = registry_->find(id);
        if (!a) continue;
        if (a->kind == world::ActorKind::Npc) {
            const bool is_clerk = a->npc.interactable_def == vendor::kIcdStorageClerk ||
                                  a->npc.dialogue_root == kStorageClerkDialogueRoot;
            if (is_clerk && dist_sq_3d(*a) < vendor::kShopRangeCm * vendor::kShopRangeCm) {
                return true;
            }
        } else if (a->kind == world::ActorKind::Station) {
            if (dist_sq_3d(*a) >= crafting::kStationRangeCm * crafting::kStationRangeCm) continue;
            if (sd && a->station.def != 0) {
                if (const auto it = sd->defs.find(a->station.def); it != sd->defs.end() && crafting::packs_crates(it->second)) {
                    return true;
                }
            }
            if (a->station.name.rfind("ProcessingStation_CratePacking_", 0) == 0 ||
                a->station.name.rfind("CraftingStation_CratePacking_", 0) == 0) {
                return true;
            }
        }
    }
    why = "must be near a Storage Clerk or Crate Packing station";
    return false;
}

svc::CrateBagsSnapshot PlayerSession::capture_crate_bags(const items::Inventory& inv, bool with_effects) const {
    return capture_crate_bags(inv, wh_storage_, with_effects);
}

svc::CrateBagsSnapshot PlayerSession::capture_crate_bags(const items::Inventory& inv,
                                                         const warehouse::Storage& wh,
                                                         bool with_effects) const {
    svc::CrateBagsSnapshot snap;
    snap.items = inv.items();
    snap.wallet = wallet_.entries();
    snap.jobs = jobs_;
    snap.known_recipes = taught_;
    snap.warehouse = wh.rows();
    if (with_effects) {
        snap.effects = effects_for_save();
        snap.replace_effects = true;
    }
    return snap;
}

void PlayerSession::cancel_crate_pickup(Connection* conn, const char* why) {
    cancel_site_use(conn, why);   // (every place that ends a crate's channel ends the use of a building site's scaffold too: an ability, a death, a sit, a mount, the client's interrupt)
    if (!crate_channel_.active) return;
    const std::string guid = crate_channel_.crate_guid;
    const FIntrepidNetworkGUID target = crate_channel_.actor_guid;
    const bool was_cracking = crate_channel_.cracking;
    crate_channel_ = {};
    if (was_cracking) ++crate_cracks_cancelled_;
    else ++crate_pickups_cancelled_;
    if (conn && !finished_ && !failed_ && target.ObjectId != 0) {
        send_channeling(*conn, crate_channeling_over(target));
    }
    spdlog::log(level_for(crate_logged_, 40), "[crates] {}: {} channel for crate {} cancelled: {}",
                name(), was_cracking ? "crowbar" : "pickup", guid, why);
}

void PlayerSession::leave_crates(const char* why) {
    cancel_crate_pickup(nullptr, why);
    if (!crate_pending_) return;

    PendingCrateOp op = std::move(*crate_pending_);
    crate_pending_.reset();
    if (is_bag_writing_kind(op.kind)) {
        crate_left_in_flight_ = true;
    }

    if (world_ && world_->ground_crates()) {
        world::OrphanCrateOp orphan;
        orphan.ticket = op.ticket;
        orphan.kind = op.kind;
        orphan.character_id = character_id_;
        orphan.crate = std::move(op.crate);
        orphan.before_bags = std::move(op.before_bags);
        orphan.save_before_on_refusal = op.save_before_on_refusal || crate_bag_held_;
        const std::string log_guid = !orphan.crate.crate_guid.empty() ? orphan.crate.crate_guid : op.personal_crate_guid;
        world_->ground_crates()->adopt_orphan(std::move(orphan));
        spdlog::info("[crates] {}: left {} for crate {} in flight on disconnect ({})", name(),
                     crate_job_kind_name(op.kind), log_guid, why);
    }
}

void PlayerSession::commit_crate_drop_local(Connection& conn, const svc::WorldCrate& crate, Clock::time_point now,
                                            bool from_db, bool drifted, bool saved_effects, bool saved_effects_non_empty) {
    items::Outcome o = inventory_.remove_cargo(crate.crate_guid);
    if (!o.ok) {
        spdlog::warn("[crates] {}: remove_cargo failed after drop commit for {}: {}", name(), crate.crate_guid, o.refusal);
        return;
    }
    for (items::Event& ev : o.events) ev.instigated = false;
    apply_outcome(conn, o, "a crate was dropped", /*with_toasts=*/false);
    if (from_db) {
        crate_bag_held_ = false;
        if (!drifted) {
            inventory_dirty_ = false;
            inventory_changed_ = false;
        } else {
            inventory_dirty_ = true;
            inventory_changed_ = true;
        }
        if (saved_effects) {
            if (pipeline_ && effects_restored_) effects_saved_sig_ = pipeline_->kept_signature();
            if (saved_effects_non_empty) effects_stored_ = true;
        }
    }
    if (world_ && world_->ground_crates()) {
        std::string err;
        const uint64_t actor_id = world_->ground_crates()->spawn(crate, crate_now_ms(), err);
        if (actor_id == 0) {
            spdlog::warn("[crates] {}: dropped crate {} committed but failed to spawn actor: {}", name(), crate.crate_guid, err);
        } else {
            spdlog::log(level_for(crate_logged_, 40), "[crates] {}: dropped crate {} on the ground (actor {}, cargo record {}, at {:.0f}, {:.0f}, {:.0f})",
                        name(), crate.crate_guid, actor_id, crate.crate_record_id, crate.x, crate.y, crate.z);
        }
    }
    ++crate_drops_committed_;
    (void)now;
}

void PlayerSession::commit_crate_pickup_local(Connection& conn, const svc::WorldCrate& crate,
                                              Clock::time_point now, bool from_db, bool drifted,
                                              bool saved_effects, bool saved_effects_non_empty) {
    if (world_ && world_->ground_crates()) {
        world_->ground_crates()->despawn(crate.crate_guid);
    }
    const svc::InventoryItem item = world::inventory_item_of_crate(crate);
    items::Outcome o = inventory_.grant_cargo(item, item_catalog());
    if (!o.ok) o = inventory_.restore_cargo(item);
    if (!o.ok) {
        spdlog::warn("[crates] {}: failed to place picked-up crate {} into cargo slot: {}", name(), crate.crate_guid, o.refusal);
        return;
    }
    apply_outcome(conn, o, "a crate was picked up", /*with_toasts=*/true);
    if (from_db) {
        crate_bag_held_ = false;
        if (!drifted) {
            inventory_dirty_ = false;
            inventory_changed_ = false;
        } else {
            inventory_dirty_ = true;
            inventory_changed_ = true;
        }
        if (saved_effects) {
            if (pipeline_ && effects_restored_) effects_saved_sig_ = pipeline_->kept_signature();
            if (saved_effects_non_empty) effects_stored_ = true;
        }
    }
    ++crate_pickups_committed_;
    spdlog::log(level_for(crate_logged_, 40), "[crates] {}: picked up ground crate {} (record {}, quality {})",
                name(), crate.crate_guid, crate.item_record_id, crate.quality);
    (void)now;
}

void PlayerSession::commit_personal_crate_mutation(Connection& conn, bool is_pack, const std::string& crate_guid,
                                                   items::Inventory planned_inv, warehouse::Storage planned_wh,
                                                   const std::vector<warehouse::Step>& steps, bool equipment_changed,
                                                   Clock::time_point now, bool from_db, bool drifted,
                                                   bool saved_effects, bool saved_effects_non_empty) {
    inventory_ = std::move(planned_inv);
    wh_storage_ = std::move(planned_wh);
    if (equipment_changed) {
        apply_gear_stats(is_pack ? "a personal crate was packed onto the back" : "a personal crate was unpacked off the back");
    }

    std::vector<bootstrap::ItemEvent> events;
    events.reserve(steps.size());
    items::Outcome eq_outcome;
    eq_outcome.ok = true;
    eq_outcome.equipment_changed = equipment_changed;
    size_t eq_marks = 0;
    for (const warehouse::Step& s : steps) {
        bootstrap::ItemEvent ev;
        ev.type = s.type;
        ev.slot = s.slot;
        ev.item = items::to_instance(s.item, &item_catalog());
        ev.count = s.count;
        ev.instigated = true;
        if (s.in_warehouse) {
            for (const WhComponent& w : wh_components_) {
                if (w.key == s.key) ev.container = w.comp.guid;
            }
        } else {
            ev.storage = bootstrap::item_storage_of(s.bag);
            if (s.bag == svc::ItemContainer::Equipment) {
                ++eq_marks;
                items::Event ie;
                ie.type = s.type;
                ie.container = s.bag;
                ie.slot = s.slot;
                ie.item = s.item;
                ie.count = s.count;
                ie.instigated = true;
                eq_outcome.events.push_back(std::move(ie));
            }
        }
        events.push_back(std::move(ev));
    }
    for (bootstrap::ItemEvent& ev : events) {
        if (ev.container) continue;
        std::vector<bootstrap::ItemEvent> one{ev};
        add_item_toasts(one, /*removals=*/true);
        ev.callout = one[0].callout;
    }

    for (size_t i = 0; i < events.size(); i += bootstrap::kMaxEventsPerChain) {
        const std::vector<bootstrap::ItemEvent> part(
            events.begin() + static_cast<std::ptrdiff_t>(i),
            events.begin() + static_cast<std::ptrdiff_t>(std::min(events.size(), i + bootstrap::kMaxEventsPerChain)));
        queue("ClientReceiveStorageEvent", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, conn, /*must_build=*/true);
        follow_linked_stack(conn, part);
    }

    if (equipment_changed) {
        queue_worn_gear(conn, eq_marks);
        note_cargo_crate(eq_outcome);
        sync_cargo(conn, now);
    }

    if (is_pack) {
        ++personal_crates_packed_;
        queue("ClientNotifyCratePackingResult",
              [](bootstrap::PlayerBootstrap& pb) { return pb.crate_packing_result(repl::CratePackResult::Success); },
              conn, /*must_build=*/true);
    } else {
        ++personal_crates_unpacked_;
        queue("ClientNotifyCrateUnpackingResult",
              [](bootstrap::PlayerBootstrap& pb) { return pb.crate_unpacking_result(repl::CrateUnpackResult::Success); },
              conn, /*must_build=*/true);
    }

    ++items_applied_;
    if (from_db) {
        crate_bag_held_ = false;
        if (!drifted) {
            inventory_dirty_ = false;
            inventory_changed_ = false;
        } else {
            inventory_dirty_ = true;
            inventory_changed_ = true;
        }
        if (saved_effects) {
            if (pipeline_ && effects_restored_) effects_saved_sig_ = pipeline_->kept_signature();
            if (saved_effects_non_empty) effects_stored_ = true;
        }
    } else {
        inventory_dirty_ = true;
        inventory_changed_ = true;
    }

    spdlog::log(level_for(crate_logged_, 40), "[crates] {}: {} personal crate {} ({} storage event(s))",
                name(), is_pack ? "packed" : "unpacked", crate_guid, events.size());
}

void PlayerSession::send_personal_crate_data(Connection& conn, const std::string& crate_guid, int64_t crate_type,
                                             int64_t item_record, const std::vector<svc::PersonalCrateContent>& contents) {
    const auto g = items::guid_of(crate_guid);
    if (!g) return;
    repl::ClientCrateContent payload;
    payload.crate_id = *g;
    payload.crate_type = crate_type;
    payload.item = item_record;
    payload.contents.reserve(contents.size());
    for (const svc::PersonalCrateContent& row : contents) {
        svc::InventoryItem it;
        it.container = svc::ItemContainer::Backpack;
        it.slot = row.slot;
        it.item_record_id = row.item_record_id;
        it.instance_guid = row.instance_guid;
        it.quantity = row.quantity;
        it.quality = row.quality;
        it.durability = row.durability;
        it.created_at_ms = row.created_at_ms;
        it.origin_node_id = row.origin_node_id;
        it.custom_data = row.custom_data;
        repl::CrateContentEntry entry;
        entry.item = items::to_instance(it, &item_catalog());
        entry.index_x = static_cast<uint32_t>(std::max(0, row.dest_x));
        entry.index_y = static_cast<uint32_t>(std::max(0, row.dest_y));
        payload.contents.push_back(std::move(entry));
    }
    ++personal_crates_fetched_;
    queue("ClientReceiveCrateData", [payload](bootstrap::PlayerBootstrap& pb) { return pb.crate_data(payload); }, conn, /*must_build=*/true);
}

void PlayerSession::drop_crate(Connection& conn, Clock::time_point now) {
    if (finished_ || failed_ || dead_ || !world_ || !world_->ground_crates()) return;
    if (bags_commit_pending() || !mail_claim_in_flight_.empty() ||
        !market_pending_.empty() || !market_queue_.empty() || node_bags_in_flight()) {
        return;
    }
    if (world_bags_saving() || world_->market_saving(character_id_) ||
        world_->mail_claim_open(character_id_) || world_->login_pending(character_id_)) {
        return;
    }
    const svc::InventoryItem* crate = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold);
    if (!crate || !room_for(8)) return;

    const GoodPosition at = checker_.good();
    if (mounted() || at.movement_mode != repl::kMoveWalking) {
        spdlog::info("[crates] {}: General_DropCrate: the crate stays on the back ({})", name(),
                     mounted() ? "the character is mounted" : "the character is not on the ground");
        return;
    }

    const int64_t now_ms = crate_now_ms();
    const auto& cg = pb_.setup().character_guid;
    const double ground_z = pile_ground(*world_, at.x, at.y, at.z);

    svc::WorldCrate wc;
    wc.crate_guid = crate->instance_guid;
    wc.item_record_id = crate->item_record_id;
    wc.crate_record_id = world_->crate_record_for_item(crate->item_record_id);
    wc.quality = crate->quality;
    wc.durability = crate->durability;
    wc.created_at_ms = crate->created_at_ms >= 1000 ? crate->created_at_ms : std::max<int64_t>(1000, now_ms);
    const int64_t fallback_node = citizenship_node_at(at.x, at.y).first;
    wc.origin_node_id = crate->origin_node_id > 0 ? crate->origin_node_id : (fallback_node > 0 ? fallback_node : 0);
    wc.custom_data = crate->custom_data;
    wc.dropper_character_id = character_id_;
    wc.dropper_guid = items::guid_hex(repl::GuidValue{cg[0], cg[1], cg[2], cg[3]});
    wc.x = at.x;
    wc.y = at.y;
    wc.z = ground_z;
    wc.yaw = static_cast<float>(at.yaw_degrees);
    wc.dropped_at_ms = now_ms;
    wc.public_at_ms = now_ms + world::kDropperLockMs;
    wc.expires_at_ms = now_ms + world::kCrateLifespanMs;

    items::Inventory after_inv = inventory_;
    const items::Outcome planned = after_inv.remove_cargo(wc.crate_guid);
    if (!planned.ok) return;

    world::CrateJobs* jobs = world_->ground_crates()->jobs();
    if (!sink_ || !jobs) {
        commit_crate_drop_local(conn, wc, now, /*from_db=*/false, /*drifted=*/false, /*saved_effects=*/false, /*saved_effects_non_empty=*/false);
        return;
    }

    const bool save_effects = effects_unsaved() || effects_to_settle();
    svc::DropWorldCrateRequest req;
    req.character_id = character_id_;
    req.crate = wc;
    req.bags = capture_crate_bags(after_inv, save_effects);
    const bool effects_non_empty = save_effects && !req.bags.effects.empty();

    PendingCrateOp pending;
    pending.kind = world::CrateJobKind::Drop;
    pending.crate = wc;
    pending.before_bags = capture_crate_bags(inventory_, /*with_effects=*/true);
    pending.save_before_on_refusal = inventory_changed_ || inventory_dirty_ || crate_bag_held_ || save_effects;
    pending.saved_effects = save_effects;
    pending.saved_effects_non_empty = effects_non_empty;

    const uint64_t ticket = jobs->submit_drop(std::move(req), sink_);
    if (ticket == 0) {
        say(conn, "You cannot drop that crate right now.", now);
        return;
    }
    pending.ticket = ticket;
    crate_pending_ = std::move(pending);
}

// ============================================================================
//  Personal storage crate RPCs (ServerFetchCrateData / Pack / Unpack)
// ============================================================================

void PlayerSession::on_fetch_crate_data(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto req = repl::parse_fetch_crate_data(rpc.call);
    if (!req) {
        spdlog::log(level_for(crate_logged_, 20), "[crates] {}: unreadable ServerFetchCrateData ({} bits)", name(), rpc.call.param_bits);
        return;
    }
    const auto refuse = [&](const std::string& why) {
        ++personal_crates_refused_;
        spdlog::log(level_for(crate_logged_, 40), "[crates] {}: ServerFetchCrateData refused: {}", name(), why);
    };
    if (finished_ || failed_ || !world_ || !world_->content() || !world_->ground_crates()) return refuse("world not ready");
    if (!within_budget(wh_budget_, "ServerFetchCrateData", now) || !room_for(2)) return;

    // The client calls ServerFetchCrateData with an all-zero CrateGuid whenever it inspects an unpacked crate shell.
    if ((req->crate_guid.a | req->crate_guid.b | req->crate_guid.c | req->crate_guid.d) == 0u) return;

    std::string gate_why;
    if (!can_use_personal_crate_station(gate_why)) return refuse(gate_why);

    const std::string crate_guid = items::guid_hex(req->crate_guid);
    if (!items::guid_of(crate_guid)) return refuse("invalid crate guid");

    const svc::InventoryItem* found = nullptr;
    if (const svc::InventoryItem* eq = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold)) {
        if (eq->instance_guid == crate_guid) found = eq;
    }
    if (!found) {
        for (int s = 0; s < items::kBackpackSlots; ++s) {
            if (const svc::InventoryItem* bp = inventory_.at(svc::ItemContainer::Backpack, s)) {
                if (bp->instance_guid == crate_guid) {
                    found = bp;
                    break;
                }
            }
        }
    }
    svc::InventoryItem wh_copy;
    if (!found) {
        if (wh_open_) {
            for (const warehouse::Spec& spec : wh_window_.specs) {
                if (spec.key.area != warehouse::Area::Cargo && spec.key.area != warehouse::Area::Items) continue;
                for (const svc::InventoryItem& it : wh_storage_.items_of(spec.key)) {
                    if (it.instance_guid == crate_guid) {
                        wh_copy = it;
                        found = &wh_copy;
                        break;
                    }
                }
                if (found) break;
            }
        }
        if (!found) {
            for (const WhComponent& w : wh_components_) {
                if (w.key.area != warehouse::Area::Items) continue;
                for (const svc::InventoryItem& it : wh_storage_.items_of(w.key)) {
                    if (it.instance_guid == crate_guid) {
                        wh_copy = it;
                        found = &wh_copy;
                        break;
                    }
                }
                if (found) break;
            }
        }
    }
    if (!found) return refuse("crate " + crate_guid + " is not owned by character");

    std::string err;
    const content::ContentDb* db = world_->content();
    const auto meta = db->item_crate_meta(found->item_record_id, err);
    if (!meta) return refuse("item " + std::to_string(found->item_record_id) + " has no crate metadata");

    if (meta->is_unpacked_personal()) {
        const auto packed_meta = db->item_crate_meta(meta->packed_crate_guid, err);
        const int64_t crate_type = packed_meta ? packed_meta->crate_guid : 0;
        send_personal_crate_data(conn, crate_guid, crate_type, found->item_record_id, {});
        return;
    }
    if (!meta->is_packed_personal()) return refuse("crate is not a personal storage crate");

    world::CrateJobs* jobs = world_->ground_crates()->jobs();
    if (!sink_ || !jobs) {
        const std::vector<svc::PersonalCrateContent> rows = world_->ground_crates()->local_get_personal_contents(crate_guid);
        send_personal_crate_data(conn, crate_guid, meta->crate_guid, found->item_record_id, rows);
        return;
    }

    if (crate_op_pending()) return refuse("another crate operation is in flight");

    const uint64_t ticket = jobs->submit_fetch_personal(crate_guid, sink_);
    if (ticket == 0) return refuse("crate worker unavailable");

    PendingCrateOp pending;
    pending.ticket = ticket;
    pending.kind = world::CrateJobKind::FetchPersonal;
    pending.fetch_purpose = PersonalFetchPurpose::FetchOnly;
    pending.personal_crate_guid = crate_guid;
    pending.personal_crate_record = found->item_record_id;
    pending.personal_crate_type = meta->crate_guid;
    crate_pending_ = std::move(pending);
}

void PlayerSession::on_pack_crate(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto req = repl::parse_pack_crate(rpc.call);
    if (!req) {
        spdlog::log(level_for(crate_logged_, 20), "[crates] {}: unreadable ServerPackCrate ({} bits)", name(), rpc.call.param_bits);
        return;
    }
    const auto refuse = [&](const std::string& why) {
        ++personal_crates_refused_;
        spdlog::log(level_for(crate_logged_, 40), "[crates] {}: ServerPackCrate refused: {}", name(), why);
        if (room_for(1)) {
            queue("ClientNotifyCratePackingResult",
                  [](bootstrap::PlayerBootstrap& pb) { return pb.crate_packing_result(repl::CratePackResult::Failure); },
                  conn, /*must_build=*/true);
        }
    };
    if (finished_ || failed_ || !world_ || !world_->content() || !world_->ground_crates()) return refuse("world not ready");
    if (!within_budget(wh_budget_, "ServerPackCrate", now) || !room_for(6)) return refuse("busy");

    std::string gate_why;
    if (!can_use_personal_crate_station(gate_why)) return refuse(gate_why);

    if (bags_commit_pending() || !mail_claim_in_flight_.empty() ||
        !market_pending_.empty() || !market_queue_.empty() || node_bags_in_flight()) {
        return refuse("another inventory action is in flight");
    }
    if (world_bags_saving() || world_->market_saving(character_id_) ||
        world_->mail_claim_open(character_id_) || world_->login_pending(character_id_)) {
        return refuse("character writes are still pending");
    }

    if (req->items.empty() || req->items.size() > kMaxPersonalCrateItems) {
        return refuse("pack item list is empty or exceeds maximum");
    }

    const std::string shell_guid = items::guid_hex(req->crate_item);
    if (!items::guid_of(shell_guid)) return refuse("invalid crate shell guid");

    const bootstrap::SessionGuids& g = pb_.setup().guids;
    const auto resolve_wh = [&](const FIntrepidNetworkGUID& obj) -> const warehouse::Spec* {
        if (!wh_open_ || obj.ObjectId == 0) return nullptr;
        for (const WhComponent& w : wh_components_) {
            if (w.comp.guid == obj) return wh_window_.find(w.key);
        }
        return nullptr;
    };
    const auto resolve_bag = [&](const FIntrepidNetworkGUID& obj) -> std::optional<svc::ItemContainer> {
        if (obj == g.backpack) return svc::ItemContainer::Backpack;
        for (int i = 0; i < items::kResourceContainers; ++i) {
            if (pb_.setup().resource_bags[static_cast<size_t>(i)].present && obj == g.resource_storage[static_cast<size_t>(i)]) {
                return items::resource_container(i);
            }
        }
        return std::nullopt;
    };

    // Locate the unpacked crate shell in CrateItemStorage (Backpack or open Warehouse Items chunk).
    bool shell_in_wh = false;
    warehouse::Key shell_wh_key;
    int shell_slot = -1;
    svc::InventoryItem shell_item;
    if (req->crate_item_storage == g.backpack) {
        for (int s = 0; s < items::kBackpackSlots; ++s) {
            if (const svc::InventoryItem* it = inventory_.at(svc::ItemContainer::Backpack, s)) {
                if (it->instance_guid == shell_guid) {
                    shell_slot = s;
                    shell_item = *it;
                    break;
                }
            }
        }
    } else if (const warehouse::Spec* spec = resolve_wh(req->crate_item_storage)) {
        if (spec->key.area != warehouse::Area::Items) return refuse("crate shell must reside in Backpack or Warehouse Items");
        for (const svc::InventoryItem& it : wh_storage_.items_of(spec->key)) {
            if (it.instance_guid == shell_guid) {
                shell_in_wh = true;
                shell_wh_key = spec->key;
                shell_slot = it.slot;
                shell_item = it;
                break;
            }
        }
    } else {
        return refuse("crate shell storage is not accessible");
    }
    if (shell_slot < 0) return refuse("unpacked crate shell not found in specified storage");

    // Strictly classify unpacked vs packed from exported DB metadata (never by name!).
    const content::ContentDb* db = world_->content();
    std::string err;
    const auto shell_meta = db->item_crate_meta(shell_item.item_record_id, err);
    if (!shell_meta || !shell_meta->is_unpacked_personal()) {
        return refuse("item " + std::to_string(shell_item.item_record_id) + " is not an unpacked personal crate");
    }
    const auto packed_meta = db->item_crate_meta(shell_meta->packed_crate_guid, err);
    if (!packed_meta || !packed_meta->is_packed_personal()) {
        return refuse("target packed crate " + std::to_string(shell_meta->packed_crate_guid) + " metadata missing");
    }
    const auto crate_def = db->crate_record(packed_meta->crate_guid, err);
    if (!crate_def || crate_def->width <= 0 || crate_def->height <= 0 ||
        static_cast<size_t>(crate_def->width) * static_cast<size_t>(crate_def->height) > kMaxPersonalCrateItems) {
        return refuse("invalid crate record dimensions");
    }
    const auto packed_info = item_catalog().info(shell_meta->packed_crate_guid);
    if (!packed_info || !packed_info->cargo_crate()) {
        return refuse("packed crate item is not a cargo crate");
    }

    // Plan all removals, grid validation, and packed placement on trial copies.
    items::Inventory trial_inv = inventory_;
    warehouse::Storage trial_wh = wh_storage_;
    std::vector<warehouse::Step> steps;
    std::vector<svc::PersonalCrateContent> packed_rows;
    packed_rows.reserve(req->items.size());
    std::vector<bool> grid(static_cast<size_t>(crate_def->width * crate_def->height), false);
    std::set<std::string> used_guids;

    const auto mint_unique_guid = [&]() -> std::string {
        std::string out;
        do {
            out = fresh_guid();
        } while (!items::guid_of(out) || trial_inv.find_guid(out) || trial_wh.holds_guid(out) || used_guids.count(out) != 0);
        used_guids.insert(out);
        return out;
    };

    // 1. Validate and deduct each item to pack into the crate grid.
    for (const repl::CratePackItem& entry : req->items) {
        if (entry.quantity <= 0) return refuse("pack item quantity must be positive");
        const std::string item_guid = items::guid_hex(entry.stack);
        if (!items::guid_of(item_guid)) return refuse("invalid item guid in pack list");
        if (item_guid == shell_guid) return refuse("cannot pack the crate shell into itself");

        bool src_in_wh = false;
        svc::ItemContainer src_bag = svc::ItemContainer::Backpack;
        warehouse::Key src_wh_key;
        int src_slot = -1;
        svc::InventoryItem src_item;

        if (const auto bag = resolve_bag(entry.source)) {
            src_bag = *bag;
            const int limit = items::is_resource(*bag) ? trial_inv.grid(*bag).cells() : items::kBackpackSlots;
            for (int s = 0; s < limit; ++s) {
                if (const svc::InventoryItem* it = trial_inv.at(*bag, s)) {
                    if (it->instance_guid == item_guid) {
                        src_slot = s;
                        src_item = *it;
                        break;
                    }
                }
            }
        } else if (const warehouse::Spec* spec = resolve_wh(entry.source)) {
            if (spec->key.area != warehouse::Area::Items && spec->key.area != warehouse::Area::Materials) {
                return refuse("pack source cannot be a cargo tab");
            }
            for (const svc::InventoryItem& it : trial_wh.items_of(spec->key)) {
                if (it.instance_guid == item_guid) {
                    src_in_wh = true;
                    src_wh_key = spec->key;
                    src_slot = it.slot;
                    src_item = it;
                    break;
                }
            }
        } else {
            return refuse("pack item source container is not accessible");
        }

        if (src_slot < 0) return refuse("pack item stack not found in source container");
        if (entry.quantity > src_item.quantity) return refuse("pack item quantity exceeds source stack");

        // Enforce crate_record.material_filter (e.g. ANY(item.resource.cert)).
        if (!db->item_matches_material_filter(src_item.item_record_id, crate_def->material_filter, err)) {
            return refuse("item " + std::to_string(src_item.item_record_id) + " does not match crate material filter");
        }

        // Validate grid footprint bounds and zero overlap (upper-bound-first subtraction avoids signed overflow).
        const auto src_info = item_catalog().info(src_item.item_record_id);
        const int iw = src_info ? std::max(1, src_info->inv_w) : 1;
        const int ih = src_info ? std::max(1, src_info->inv_h) : 1;
        if (entry.dest_x < 0 || entry.dest_y < 0 ||
            entry.dest_x >= crate_def->width || entry.dest_y >= crate_def->height ||
            iw > crate_def->width - entry.dest_x || ih > crate_def->height - entry.dest_y) {
            return refuse("item footprint does not fit within crate grid bounds");
        }
        for (int dy = 0; dy < ih; ++dy) {
            for (int dx = 0; dx < iw; ++dx) {
                const size_t cell = static_cast<size_t>((entry.dest_y + dy) * crate_def->width + (entry.dest_x + dx));
                if (grid[cell]) return refuse("item footprint overlaps another item in crate grid");
                grid[cell] = true;
            }
        }

        const bool whole_stack = (entry.quantity == src_item.quantity);
        // Remove from trial storage.
        if (src_in_wh) {
            if (whole_stack) {
                trial_wh.erase(src_wh_key, src_slot);
            } else {
                svc::InventoryItem left = src_item;
                left.quantity -= entry.quantity;
                trial_wh.put(src_wh_key, src_slot, left);
            }
            warehouse::Step step;
            step.type = repl::StorageEventType::Remove;
            step.in_warehouse = true;
            step.key = src_wh_key;
            step.slot = src_slot;
            step.item = src_item;
            step.count = whole_stack ? 0 : entry.quantity;
            steps.push_back(std::move(step));
        } else {
            const items::Outcome rem = trial_inv.consume(src_bag, src_slot, item_guid, entry.quantity);
            if (!rem.ok) return refuse("failed to remove source stack: " + rem.refusal);
            for (const items::Event& ev : rem.events) {
                warehouse::Step step;
                step.type = ev.type;
                step.in_warehouse = false;
                step.bag = ev.container;
                step.slot = ev.slot;
                step.item = ev.item;
                step.count = ev.count;
                steps.push_back(std::move(step));
            }
        }

        svc::PersonalCrateContent row;
        row.slot = entry.dest_y * crate_def->width + entry.dest_x;
        row.dest_x = entry.dest_x;
        row.dest_y = entry.dest_y;
        row.item_record_id = src_item.item_record_id;
        row.instance_guid = (whole_stack && used_guids.count(item_guid) == 0 && !trial_inv.find_guid(item_guid) && !trial_wh.holds_guid(item_guid))
                                ? (used_guids.insert(item_guid), item_guid)
                                : mint_unique_guid();
        row.quantity = entry.quantity;
        row.quality = std::clamp(src_item.quality, items::kMinQuality, items::kMaxQuality);
        row.durability = src_item.durability;
        row.created_at_ms = src_item.created_at_ms >= 1000 ? src_item.created_at_ms : std::max<int64_t>(1000, crate_now_ms());
        row.origin_node_id = src_item.origin_node_id;
        row.custom_data = src_item.custom_data;
        packed_rows.push_back(std::move(row));
    }

    // 2. Consume 1 unpacked crate shell.
    const bool whole_shell = (shell_item.quantity <= 1);
    if (shell_in_wh) {
        if (whole_shell) {
            trial_wh.erase(shell_wh_key, shell_slot);
        } else {
            svc::InventoryItem left = shell_item;
            left.quantity -= 1;
            trial_wh.put(shell_wh_key, shell_slot, left);
        }
        warehouse::Step step;
        step.type = repl::StorageEventType::Remove;
        step.in_warehouse = true;
        step.key = shell_wh_key;
        step.slot = shell_slot;
        step.item = shell_item;
        step.count = whole_shell ? 0 : 1;
        steps.push_back(std::move(step));
    } else {
        const items::Outcome rem = trial_inv.consume(svc::ItemContainer::Backpack, shell_slot, shell_guid, 1);
        if (!rem.ok) return refuse("failed to consume crate shell: " + rem.refusal);
        for (const items::Event& ev : rem.events) {
            warehouse::Step step;
            step.type = ev.type;
            step.in_warehouse = false;
            step.bag = ev.container;
            step.slot = ev.slot;
            step.item = ev.item;
            step.count = ev.count;
            steps.push_back(std::move(step));
        }
    }

    // 3. Build the newly packed crate item and validate destination (open Area::Cargo OR Equipment slot 53).
    const int64_t now_ms = crate_now_ms();
    const auto packed_rec = db->item(shell_meta->packed_crate_guid, err);
    const GoodPosition at = checker_.good();
    const int64_t fallback_node = citizenship_node_at(at.x, at.y).first;

    svc::InventoryItem packed_item;
    packed_item.item_record_id = shell_meta->packed_crate_guid;
    packed_item.instance_guid = mint_unique_guid();
    packed_item.quantity = 1;
    packed_item.quality = std::clamp(shell_item.quality, items::kMinQuality, items::kMaxQuality);
    packed_item.durability = packed_rec ? packed_rec->max_durability_at(packed_item.quality) : shell_item.durability;
    packed_item.created_at_ms = std::max<int64_t>(1000, now_ms);
    packed_item.origin_node_id = shell_item.origin_node_id > 0 ? shell_item.origin_node_id : (fallback_node > 0 ? fallback_node : 0);

    bool equipment_changed = false;

    if (req->cargo_storage_dest.ObjectId != 0) {
        const warehouse::Spec* dest_spec = resolve_wh(req->cargo_storage_dest);
        if (!dest_spec || dest_spec->key.area != warehouse::Area::Cargo) {
            return refuse("pack destination is not an open warehouse cargo tab");
        }
        const std::string why = warehouse::detail::why_not_here(*dest_spec, req->cargo_storage_dest_slot, packed_item, trial_wh, item_catalog(), nullptr);
        if (!why.empty()) return refuse("pack destination cargo slot unavailable: " + why);

        packed_item.container = svc::ItemContainer::Backpack;
        packed_item.slot = req->cargo_storage_dest_slot;
        trial_wh.put(dest_spec->key, req->cargo_storage_dest_slot, packed_item);

        warehouse::Step step;
        step.type = repl::StorageEventType::Add;
        step.in_warehouse = true;
        step.key = dest_spec->key;
        step.slot = req->cargo_storage_dest_slot;
        step.item = packed_item;
        step.count = 0;
        steps.push_back(std::move(step));
    } else {
        if (trial_inv.at(svc::ItemContainer::Equipment, items::equip::CargoHold) != nullptr) {
            return refuse("already carrying a crate in slot 53");
        }
        const items::Outcome added = trial_inv.grant_cargo(packed_item, item_catalog());
        if (!added.ok) return refuse("cannot equip packed crate into slot 53: " + added.refusal);
        equipment_changed = true;
        for (const items::Event& ev : added.events) {
            warehouse::Step step;
            step.type = ev.type;
            step.in_warehouse = false;
            step.bag = ev.container;
            step.slot = ev.slot;
            step.item = ev.item;
            step.count = ev.count;
            steps.push_back(std::move(step));
        }
    }

    // 4. Commit atomically (local fallback when no sink attached, else single Postgres PackPersonalCrate RPC).
    world::CrateJobs* jobs = world_->ground_crates()->jobs();
    if (!sink_ || !jobs) {
        world_->ground_crates()->local_set_personal_contents(packed_item.instance_guid, std::move(packed_rows));
        commit_personal_crate_mutation(conn, /*is_pack=*/true, packed_item.instance_guid,
                                       std::move(trial_inv), std::move(trial_wh), steps, equipment_changed,
                                       now, /*from_db=*/false, /*drifted=*/false, /*saved_effects=*/false, /*saved_effects_non_empty=*/false);
        return;
    }

    const bool save_effects = effects_unsaved() || effects_to_settle();
    const bool save_before = inventory_changed_ || inventory_dirty_ || crate_bag_held_ || save_effects;
    if (inventory_dirty_ || inventory_changed_) {
        hand_over_inventory("flush before personal crate pack", /*periodic=*/false);
    }

    svc::PackPersonalCrateRequest pack_req;
    pack_req.character_id = character_id_;
    pack_req.crate_guid = packed_item.instance_guid;
    pack_req.contents = std::move(packed_rows);
    pack_req.bags = capture_crate_bags(trial_inv, trial_wh, save_effects);
    const bool effects_non_empty = save_effects && !pack_req.bags.effects.empty();

    PendingCrateOp pending;
    pending.kind = world::CrateJobKind::PackPersonal;
    pending.personal_crate_guid = packed_item.instance_guid;
    pending.before_bags = capture_crate_bags(inventory_, wh_storage_, /*with_effects=*/true);
    pending.save_before_on_refusal = save_before;
    pending.saved_effects = save_effects;
    pending.saved_effects_non_empty = effects_non_empty;
    pending.planned_inventory = std::move(trial_inv);
    pending.planned_warehouse = std::move(trial_wh);
    pending.planned_steps = std::move(steps);
    pending.planned_equipment_changed = equipment_changed;

    const uint64_t ticket = jobs->submit_pack_personal(std::move(pack_req), sink_);
    if (ticket == 0) return refuse("crate worker unavailable");
    pending.ticket = ticket;
    crate_pending_ = std::move(pending);
}

void PlayerSession::on_unpack_crate(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto req = repl::parse_unpack_crate(rpc.call);
    if (!req) {
        spdlog::log(level_for(crate_logged_, 20), "[crates] {}: unreadable ServerUnpackCrate ({} bits)", name(), rpc.call.param_bits);
        return;
    }
    const auto refuse = [&](const std::string& why) {
        ++personal_crates_refused_;
        spdlog::log(level_for(crate_logged_, 40), "[crates] {}: ServerUnpackCrate refused: {}", name(), why);
        if (room_for(1)) {
            queue("ClientNotifyCrateUnpackingResult",
                  [](bootstrap::PlayerBootstrap& pb) { return pb.crate_unpacking_result(repl::CrateUnpackResult::Failure); },
                  conn, /*must_build=*/true);
        }
    };
    // Decision A3: refuse bInCaravan == true until Caravans.
    if (req->in_caravan) return refuse("unpacking inside a caravan is not yet supported");

    if (finished_ || failed_ || !world_ || !world_->content() || !world_->ground_crates()) return refuse("world not ready");
    if (!within_budget(wh_budget_, "ServerUnpackCrate", now) || !room_for(6)) return refuse("busy");

    std::string gate_why;
    if (!can_use_personal_crate_station(gate_why)) return refuse(gate_why);

    if (bags_commit_pending() || !mail_claim_in_flight_.empty() ||
        !market_pending_.empty() || !market_queue_.empty() || node_bags_in_flight()) {
        return refuse("another inventory action is in flight");
    }
    if (world_bags_saving() || world_->market_saving(character_id_) ||
        world_->mail_claim_open(character_id_) || world_->login_pending(character_id_)) {
        return refuse("character writes are still pending");
    }

    const std::string crate_guid = items::guid_hex(req->crate_item_id);
    if (!items::guid_of(crate_guid)) return refuse("invalid crate guid");

    // Locate packed personal crate in Equipment slot 53 or open Warehouse Area::Cargo.
    bool in_wh = false;
    warehouse::Key wh_key;
    int slot = -1;
    svc::InventoryItem found;
    if (const svc::InventoryItem* eq = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold)) {
        if (eq->instance_guid == crate_guid) {
            slot = items::equip::CargoHold;
            found = *eq;
        }
    }
    if (slot < 0 && wh_open_) {
        for (const warehouse::Spec& spec : wh_window_.specs) {
            if (spec.key.area != warehouse::Area::Cargo) continue;
            for (const svc::InventoryItem& it : wh_storage_.items_of(spec.key)) {
                if (it.instance_guid == crate_guid) {
                    in_wh = true;
                    wh_key = spec.key;
                    slot = it.slot;
                    found = it;
                    break;
                }
            }
            if (slot >= 0) break;
        }
    }
    if (slot < 0) return refuse("packed personal crate not found in slot 53 or open warehouse cargo tab");

    std::string err;
    const auto meta = world_->content()->item_crate_meta(found.item_record_id, err);
    if (!meta || !meta->is_packed_personal()) {
        return refuse("item " + std::to_string(found.item_record_id) + " is not a packed personal crate");
    }

    world::CrateJobs* jobs = world_->ground_crates()->jobs();
    if (!sink_ || !jobs) {
        const std::vector<svc::PersonalCrateContent> contents = world_->ground_crates()->local_get_personal_contents(crate_guid);
        begin_unpack_personal_crate_with_contents(conn, crate_guid, in_wh, wh_key, slot, contents, now);
        return;
    }

    const uint64_t ticket = jobs->submit_fetch_personal(crate_guid, sink_);
    if (ticket == 0) return refuse("crate worker unavailable");

    PendingCrateOp pending;
    pending.ticket = ticket;
    pending.kind = world::CrateJobKind::FetchPersonal;
    pending.fetch_purpose = PersonalFetchPurpose::Unpack;
    pending.personal_crate_guid = crate_guid;
    pending.personal_crate_record = found.item_record_id;
    pending.personal_crate_type = meta->crate_guid;
    pending.personal_crate_in_warehouse = in_wh;
    pending.personal_crate_wh_key = wh_key;
    pending.personal_crate_slot = slot;
    crate_pending_ = std::move(pending);
}

void PlayerSession::begin_unpack_personal_crate_with_contents(Connection& conn, const std::string& crate_guid,
                                                              bool in_warehouse, const warehouse::Key& wh_key, int slot,
                                                              const std::vector<svc::PersonalCrateContent>& contents,
                                                              Clock::time_point now) {
    const auto refuse = [&](const std::string& why) {
        ++personal_crates_refused_;
        spdlog::log(level_for(crate_logged_, 40), "[crates] {}: unpack of crate {} refused: {}", name(), crate_guid, why);
        if (room_for(1)) {
            queue("ClientNotifyCrateUnpackingResult",
                  [](bootstrap::PlayerBootstrap& pb) { return pb.crate_unpacking_result(repl::CrateUnpackResult::Failure); },
                  conn, /*must_build=*/true);
        }
    };
    std::string gate_why;
    if (!can_use_personal_crate_station(gate_why)) return refuse(gate_why);
    if (in_warehouse && (!wh_open_ || !wh_window_.find(wh_key))) return refuse("warehouse window closed before unpack");

    items::Inventory trial_inv = inventory_;
    warehouse::Storage trial_wh = wh_storage_;
    std::vector<warehouse::Step> steps;
    bool equipment_changed = false;

    // 1. Remove the packed crate on trial copies (re-verifying it is still in place).
    if (in_warehouse) {
        const svc::InventoryItem* cur = trial_wh.at(wh_key, slot);
        if (!cur || cur->instance_guid != crate_guid) return refuse("packed crate moved before unpack");
        warehouse::Step rem;
        rem.type = repl::StorageEventType::Remove;
        rem.in_warehouse = true;
        rem.key = wh_key;
        rem.slot = slot;
        rem.item = *cur;
        rem.count = 0;
        steps.push_back(std::move(rem));
        trial_wh.erase(wh_key, slot);
    } else {
        const svc::InventoryItem* cur = trial_inv.at(svc::ItemContainer::Equipment, items::equip::CargoHold);
        if (!cur || cur->instance_guid != crate_guid) return refuse("packed crate moved before unpack");
        const items::Outcome rem = trial_inv.remove_cargo(crate_guid);
        if (!rem.ok) return refuse("cannot remove packed crate from slot 53: " + rem.refusal);
        equipment_changed = true;
        for (const items::Event& ev : rem.events) {
            warehouse::Step step;
            step.type = ev.type;
            step.in_warehouse = false;
            step.bag = ev.container;
            step.slot = ev.slot;
            step.item = ev.item;
            step.count = ev.count;
            steps.push_back(std::move(step));
        }
    }

    // 2. Pre-check full destination capacity on trial copies so zero items are lost on refusal.
    std::set<std::string> used_guids;
    const auto mint_unique_guid = [&]() -> std::string {
        std::string out;
        do {
            out = fresh_guid();
        } while (!items::guid_of(out) || trial_inv.find_guid(out) || trial_wh.holds_guid(out) || used_guids.count(out) != 0);
        used_guids.insert(out);
        return out;
    };

    const auto try_place_in_wh = [&](const svc::InventoryItem& proto, const items::ItemInfo& info, int32_t& remaining) {
        if (!wh_open_ || remaining <= 0) return;
        const warehouse::Area want_area = info.resource ? warehouse::Area::Materials : warehouse::Area::Items;
        for (const warehouse::Spec& spec : wh_window_.specs) {
            if (spec.key.area != want_area) continue;
            add_into_warehouse_spec(trial_wh, spec, proto, info, item_catalog(), mint_unique_guid, steps, remaining);
            if (remaining <= 0) break;
        }
    };
    const auto try_place_in_bags = [&](const svc::InventoryItem& proto, const items::ItemInfo& info, int32_t& remaining) {
        if (remaining <= 0) return;
        const int32_t chunk_max = std::max(1, info.max_stack);
        std::vector<svc::InventoryItem> pieces;
        int32_t left = remaining;
        while (left > 0) {
            svc::InventoryItem piece = proto;
            piece.quantity = std::min(left, chunk_max);
            if (pieces.empty() && items::guid_of(proto.instance_guid) &&
                used_guids.count(proto.instance_guid) == 0 && !trial_inv.find_guid(proto.instance_guid) && !trial_wh.holds_guid(proto.instance_guid)) {
                used_guids.insert(proto.instance_guid);
                piece.instance_guid = proto.instance_guid;
            } else {
                piece.instance_guid = mint_unique_guid();
            }
            left -= piece.quantity;
            pieces.push_back(std::move(piece));
        }
        items::GrantResult res = trial_inv.grant_what_fits(std::move(pieces), item_catalog());
        if (!res.outcome.ok) return;
        for (const items::Event& ev : res.outcome.events) {
            warehouse::Step step;
            step.type = ev.type;
            step.in_warehouse = false;
            step.bag = ev.container;
            step.slot = ev.slot;
            step.item = ev.item;
            step.count = ev.count;
            steps.push_back(std::move(step));
        }
        int32_t unplaced = 0;
        for (const svc::InventoryItem& r : res.rest) unplaced += r.quantity;
        remaining = unplaced;
    };

    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    for (const svc::PersonalCrateContent& row : contents) {
        const auto info = item_catalog().info(row.item_record_id);
        if (!info) return refuse("unknown item record " + std::to_string(row.item_record_id) + " inside crate");
        std::string err;
        const auto rec = db ? db->item(row.item_record_id, err) : std::nullopt;
        svc::InventoryItem proto;
        proto.container = svc::ItemContainer::Backpack;
        proto.item_record_id = row.item_record_id;
        proto.instance_guid = row.instance_guid;
        proto.quantity = row.quantity;
        proto.quality = std::clamp(row.quality, items::kMinQuality, items::kMaxQuality);
        proto.durability = row.durability > 0.0f ? row.durability : (rec ? rec->max_durability_at(proto.quality) : 0.0f);
        proto.created_at_ms = row.created_at_ms >= 1000 ? row.created_at_ms : std::max<int64_t>(1000, crate_now_ms());
        proto.origin_node_id = row.origin_node_id;
        proto.custom_data = row.custom_data;

        int32_t remaining = row.quantity;
        if (in_warehouse && wh_open_) {
            try_place_in_wh(proto, *info, remaining);
            try_place_in_bags(proto, *info, remaining);
        } else {
            try_place_in_bags(proto, *info, remaining);
            try_place_in_wh(proto, *info, remaining);
        }
        if (remaining > 0) {
            return refuse("not enough space in bags or open warehouse to unpack all contents");
        }
    }

    // 3. Commit atomically.
    world::CrateJobs* jobs = world_->ground_crates()->jobs();
    if (!sink_ || !jobs) {
        world_->ground_crates()->local_take_personal_contents(crate_guid);
        commit_personal_crate_mutation(conn, /*is_pack=*/false, crate_guid,
                                       std::move(trial_inv), std::move(trial_wh), steps, equipment_changed,
                                       now, /*from_db=*/false, /*drifted=*/false, /*saved_effects=*/false, /*saved_effects_non_empty=*/false);
        return;
    }

    const bool save_effects = effects_unsaved() || effects_to_settle();
    const bool save_before = inventory_changed_ || inventory_dirty_ || crate_bag_held_ || save_effects;
    // Flush any unsaved pre-unpack bag/warehouse mutations (e.g., moving the packed crate into Cargo)
    // before setting crate_pending_, so CharacterSaver drains them before UnpackPersonalCrate checks DB ownership.
    if (inventory_dirty_ || inventory_changed_) {
        hand_over_inventory("flush before personal crate unpack", /*periodic=*/false);
    }

    svc::UnpackPersonalCrateRequest unpack_req;
    unpack_req.character_id = character_id_;
    unpack_req.crate_guid = crate_guid;
    unpack_req.bags = capture_crate_bags(trial_inv, trial_wh, save_effects);
    const bool effects_non_empty = save_effects && !unpack_req.bags.effects.empty();

    PendingCrateOp pending;
    pending.kind = world::CrateJobKind::UnpackPersonal;
    pending.personal_crate_guid = crate_guid;
    pending.before_bags = capture_crate_bags(inventory_, wh_storage_, /*with_effects=*/true);
    pending.save_before_on_refusal = save_before;
    pending.saved_effects = save_effects;
    pending.saved_effects_non_empty = effects_non_empty;
    pending.planned_inventory = std::move(trial_inv);
    pending.planned_warehouse = std::move(trial_wh);
    pending.planned_steps = std::move(steps);
    pending.planned_equipment_changed = equipment_changed;

    const uint64_t ticket = jobs->submit_unpack_personal(std::move(unpack_req), sink_);
    if (ticket == 0) return refuse("crate worker unavailable");
    pending.ticket = ticket;
    crate_pending_ = std::move(pending);
}

// ============================================================================
//  Ground crate interaction, Crowbar Break-Open, and Cracked Crate Loot
// ============================================================================

void PlayerSession::on_crate_interact(Connection& conn, const world::WorldActor& actor, uint16_t zone, Clock::time_point now) {
    const auto ignore = [&](const std::string& why) {
        ++interact_ignored_;
        spdlog::log(level_for(crate_logged_, 40), "[crates] {}: interact (zone {}) with crate actor {} ignored: {}", name(), zone, actor.id, why);
    };
    if (finished_ || failed_ || dead_ || mounted()) return ignore("character cannot interact right now");
    if (!world_ || !world_->ground_crates() || !view_) return ignore("world has no ground crates");
    if (view_->state_of(actor.id) != world::ClientState::Awake) return ignore("client does not have that crate open");

    const world::GroundCrateEntry* entry = world_->ground_crates()->find_by_actor(actor.id);
    if (!entry) return ignore("the crate is no longer on the ground");

    // Once cracked, Input 0 opens the crate's LootStorage pile (never picks up the crate!).
    if (entry->cracked) {
        if (zone == 0) {
            open_cracked_crate_loot(conn, *entry, actor, now);
            return;
        }
        return ignore("cracked crate only supports loot interaction (zone 0)");
    }

    if (bags_commit_pending() || !mail_claim_in_flight_.empty() ||
        !market_pending_.empty() || !market_queue_.empty() || node_bags_in_flight()) {
        return ignore("another inventory action is in flight");
    }
    if (gather_.node != 0 || foliage_.row != kNoInstance || quick_active() || fishing_.has_value() || sport_.has_value()) {
        return ignore("another channel is active");
    }
    if (world_bags_saving() || world_->market_saving(character_id_) ||
        world_->mail_claim_open(character_id_) || world_->login_pending(character_id_)) {
        return ignore("character writes are still pending");
    }

    const GoodPosition at = checker_.good();
    const double distance = std::hypot(actor.x - at.x, actor.y - at.y);
    if (distance > world::kPickupRangeCm) {
        return ignore("crate is " + std::to_string(static_cast<int>(distance)) + " cm away (max 210 cm)");
    }

    const int64_t now_ms = crate_now_ms();
    if (now_ms >= entry->crate.expires_at_ms) return ignore("the crate has expired");
    if (entry->claiming) return ignore("the crate is already being claimed");

    if (zone == 0) {
        if (inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold) != nullptr) {
            say(conn, world::kCargoFullCallout, now);
            return ignore("already carrying a crate");
        }
        if (now_ms < entry->crate.public_at_ms && character_id_ != entry->crate.dropper_character_id) {
            say(conn, world::kCargoLockedCallout, now);
            return ignore("crate is locked to its dropper");
        }
        if (crate_channel_.active) {
            if (crate_channel_.actor_id == actor.id && !crate_channel_.cracking) return;
            cancel_crate_pickup(&conn, "started picking up another crate");
        }
        if (!room_for(4)) return;

        break_stealth_for_action(conn, now);
        crate_channel_ = {};
        crate_channel_.active = true;
        crate_channel_.cracking = false;
        crate_channel_.actor_id = actor.id;
        crate_channel_.crate_guid = entry->crate.crate_guid;
        crate_channel_.actor_guid = actor.actor.guid;
        crate_channel_.interactable_guid = component_guid_of(actor, actor.npc.interact_component);
        crate_channel_.started = now;
        crate_channel_.end = now + world::kPickupChannelDuration;
        crate_channel_.start_x = at.x;
        crate_channel_.start_y = at.y;
        ++crate_pickups_started_;
        send_channeling(conn, crate_channeling_start(actor.actor.guid));
        spdlog::log(level_for(crate_logged_, 40), "[crates] {}: started 1.0 s pickup channel for crate {} (actor {}, {:.0f} cm away)",
                    name(), entry->crate.crate_guid, actor.id, distance);
        return;
    }

    if (zone == 1) {
        // Crowbar Break-Open (Input 1): only unlocked after the 10-second dropper lock expires.
        if (now_ms < entry->crate.public_at_ms) {
            say(conn, world::kCargoLockedCallout, now);
            return ignore("crate is still in 10s dropper lock");
        }
        const double loot_pct = crowbar_loot_percent();
        if (loot_pct <= 0.0) {
            say(conn, world::kCrowbarRequiredCallout, now);
            return ignore("no crowbar equipped in slot 41");
        }
        if (crate_channel_.active) {
            if (crate_channel_.actor_id == actor.id && crate_channel_.cracking) return;
            cancel_crate_pickup(&conn, "started breaking open a crate");
        }
        if (!room_for(4)) return;

        break_stealth_for_action(conn, now);
        crate_channel_ = {};
        crate_channel_.active = true;
        crate_channel_.cracking = true;
        crate_channel_.actor_id = actor.id;
        crate_channel_.crate_guid = entry->crate.crate_guid;
        crate_channel_.actor_guid = actor.actor.guid;
        crate_channel_.interactable_guid = component_guid_of(actor, actor.npc.interact_component);
        crate_channel_.started = now;
        crate_channel_.end = now + world::kCrackChannelDuration;
        crate_channel_.start_x = at.x;
        crate_channel_.start_y = at.y;
        crate_channel_.crowbar_loot_pct = loot_pct;
        ++crate_cracks_started_;
        send_channeling(conn, crate_channeling_start(actor.actor.guid));
        spdlog::log(level_for(crate_logged_, 40), "[crates] {}: started 10.0 s crowbar break-open for crate {} (actor {}, pct {:.2f})",
                    name(), entry->crate.crate_guid, actor.id, loot_pct);
        return;
    }

    ignore("unknown crate interaction zone");
}

void PlayerSession::commit_crate_crack_local(Connection& conn, const svc::WorldCrate& crate, uint64_t actor_id,
                                             double loot_pct, const std::vector<svc::PersonalCrateContent>& personal_contents,
                                             Clock::time_point now) {
    (void)actor_id;
    const int64_t now_ms = crate_now_ms();
    // Decision A4: cracking another player's crate flags the cracker Combatant (60 s).
    if (!crate.dropper_character_id.empty() && crate.dropper_character_id != character_id_) {
        pvp_mark_flagged(pvp_world_now(now));
        pvp_send_alignments(conn, "breaking open another player's crate");
    }

    const double pct = std::clamp(loot_pct, 0.0, 1.0);
    const auto scale_qty = [&](int64_t base_qty) -> int32_t {
        const int64_t scaled = static_cast<int64_t>(std::llround(static_cast<double>(std::max<int64_t>(1, base_qty)) * pct));
        return static_cast<int32_t>(std::clamp<int64_t>(scaled, 1, 1 << 20));
    };

    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    std::string err;
    const auto meta = db ? db->item_crate_meta(crate.item_record_id, err) : std::nullopt;
    std::vector<world::CrackedLootStack> loot;

    // 1. Non-personal commodity/construction/sportfish crates with a CargoLootTableId (Stolen_Commodity_T1..T5).
    if (meta && meta->cargo_loot_table_guid != 0 && world_) {
        std::string why;
        std::optional<combat::RewardBook> book = world_->reward_book_of({meta->cargo_loot_table_guid}, why);
        std::unique_ptr<stats::CharacterStats::Evaluation> run = book ? gather_run(why) : nullptr;
        if (book && run) {
            gather::Gathering* g = npc_world_ ? npc_world_->gathering() : nullptr;
            stats::SplitMix fallback;
            combat::RollContext ctx;
            ctx.npc = run.get();
            ctx.player_level = progress_.level;
            ctx.loot_max_level = progress_.level;
            ctx.avg_luck = combat::luck_of(*run);   // (a crate is cracked by the one player: his Luck)
            ctx.rng = g ? &g->rng() : &fallback;
            const combat::Rolled rolled = book->roll({meta->cargo_loot_table_guid}, ctx);
            for (const std::vector<combat::RolledItem>* list : {&rolled.loot, &rolled.direct}) {
                for (const combat::RolledItem& it : *list) {
                    if (it.item <= 0 || it.quantity <= 0) continue;
                    const auto rec = db ? db->item(it.item, err) : std::nullopt;
                    world::CrackedLootStack s;
                    s.item_record_id = it.item;
                    s.quantity = scale_qty(it.quantity);
                    s.quality = it.quality > 0 ? std::clamp(it.quality, items::kMinQuality, items::kMaxQuality) : std::max(1, world_->item_quality(it.item));
                    s.durability = rec ? rec->max_durability_at(s.quality) : 0.0f;
                    s.created_at_ms = now_ms;
                    s.origin_node_id = crate.origin_node_id;
                    loot.push_back(std::move(s));
                }
            }
        } else {
            spdlog::warn("[crates] {}: could not roll cargo_loot_table {} for crate {}: {}", name(), meta->cargo_loot_table_guid, crate.crate_guid, why);
        }
    }

    // 2. Personal packed crate: drop scaled packed resource certificate stacks preserving quality/origin/custom_data.
    if (loot.empty() && !personal_contents.empty()) {
        for (const svc::PersonalCrateContent& row : personal_contents) {
            if (row.item_record_id <= 0 || row.quantity <= 0) continue;
            const auto rec = db ? db->item(row.item_record_id, err) : std::nullopt;
            world::CrackedLootStack s;
            s.item_record_id = row.item_record_id;
            s.quantity = scale_qty(row.quantity);
            s.quality = std::clamp(row.quality, items::kMinQuality, items::kMaxQuality);
            s.durability = row.durability > 0.0f ? row.durability : (rec ? rec->max_durability_at(s.quality) : 0.0f);
            s.created_at_ms = row.created_at_ms >= 1000 ? row.created_at_ms : now_ms;
            s.origin_node_id = row.origin_node_id;
            s.custom_data = row.custom_data;
            loot.push_back(std::move(s));
        }
    }

    // 3. Fallback (never spawn an empty broken pile): 1x Resource_PlayerCommodity_Stolen.
    if (loot.empty()) {
        const auto rec = db ? db->item(world::kItemStolenCommodity, err) : std::nullopt;
        world::CrackedLootStack s;
        s.item_record_id = world::kItemStolenCommodity;
        s.quantity = 1;
        s.quality = world_ ? std::max(1, world_->item_quality(world::kItemStolenCommodity)) : 1;
        s.durability = rec ? rec->max_durability_at(s.quality) : 0.0f;
        s.created_at_ms = now_ms;
        s.origin_node_id = crate.origin_node_id;
        loot.push_back(std::move(s));
    }

    int top_rarity = 0;
    bool has_equipment = false;
    for (const world::CrackedLootStack& s : loot) {
        if (world_) top_rarity = std::max(top_rarity, world_->item_rarity_facts(s.item_record_id).rarity_of(s.quality));
        if (items::is_equipment(item_catalog(), s.item_record_id)) has_equipment = true;
    }

    if (!world_ || !world_->ground_crates() ||
        !world_->ground_crates()->crack(crate.crate_guid, std::move(loot), top_rarity, has_equipment, now_ms + world::kCrackedLootExpiryMs)) {
        spdlog::warn("[crates] {}: failed to transition cracked ground crate {}", name(), crate.crate_guid);
        return;
    }

    ++crate_cracks_committed_;
    spdlog::log(level_for(crate_logged_, 40), "[crates] {}: cracked ground crate {} (record {}, pct {:.2f})",
                name(), crate.crate_guid, crate.item_record_id, pct);

    if (const world::GroundCrateEntry* cracked = world_->ground_crates()->find_by_guid(crate.crate_guid)) {
        if (const world::WorldActor* actor = registry_ ? registry_->find(cracked->actor_id) : nullptr) {
            open_cracked_crate_loot(conn, *cracked, *actor, now);
        }
    }
}

void PlayerSession::open_cracked_crate_loot(Connection& conn, const world::GroundCrateEntry& entry,
                                            const world::WorldActor& actor, Clock::time_point now) {
    const auto ignore = [&](const std::string& why) {
        ++loot_refused_;
        spdlog::log(level_for(loot_logged_), "[crates] {}: cracked crate {} loot not opened: {}", name(), entry.crate.crate_guid, why);
    };
    if (!within_budget(loot_budget_, "a cracked crate loot interaction", now)) return;
    if (!entry.cracked || entry.loot_remaining() == 0) return ignore("there is nothing left in it");
    const GoodPosition at = checker_.good();
    if (std::hypot(actor.x - at.x, actor.y - at.y) > kInteractRangeCm) return ignore("it is out of reach");
    if (!room_for(2)) return;

    break_stealth_for_action(conn, now);
    repl::StoragePayload data;
    data.maximum_items = static_cast<int32_t>(entry.loot.size());
    data.client_retrieve_only = true;
    const repl::GuidValue me{pb_.setup().character_guid[0], pb_.setup().character_guid[1], pb_.setup().character_guid[2], pb_.setup().character_guid[3]};
    const int64_t created = crate_now_ms();
    for (size_t i = 0; i < entry.loot.size(); ++i) {
        repl::StorageSlot slot;
        const world::CrackedLootStack& s = entry.loot[i];
        if (!s.taken) {
            svc::InventoryItem it;
            it.container = svc::ItemContainer::Backpack;
            it.item_record_id = s.item_record_id;
            it.instance_guid = items::guid_hex(cracked_loot_guid(entry.actor_id, i));
            it.quantity = static_cast<int32_t>(std::min<int32_t>(s.quantity, 1 << 20));
            it.quality = s.quality;
            it.durability = s.durability;
            it.created_at_ms = s.created_at_ms >= 1000 ? s.created_at_ms : created;
            it.origin_node_id = s.origin_node_id;
            it.custom_data = s.custom_data;
            slot.item = items::to_instance(it, &item_catalog());
            slot.slot = static_cast<int32_t>(i);
            slot.check_loot_permission = true;
            slot.loot_permission.push_back(me);
        }
        data.storage.push_back(std::move(slot));
    }
    const FIntrepidNetworkGUID loot_actor_guid = actor.actor.guid;
    loot_actor_ = entry.actor_id;
    ++loot_opens_;
    spdlog::log(level_for(loot_logged_), "[crates] {}: opens loot of cracked crate {} ({} stack(s))", name(), entry.crate.crate_guid, entry.loot_remaining());
    queue("ClientReceiveLootStoragePayload", [loot_actor_guid, data](bootstrap::PlayerBootstrap& pb) { return pb.loot_payload(loot_actor_guid, data); }, conn, /*must_build=*/true);
}

bool PlayerSession::on_cracked_crate_loot_request(Connection& conn, const std::vector<repl::ItemStorageEvent>& events, Clock::time_point now) {
    if (!world_ || !world_->ground_crates() || !registry_) return false;
    const world::GroundCrateEntry* entry = world_->ground_crates()->find_by_actor(loot_actor_);
    if (!entry || !entry->cracked) return false;

    const auto refuse = [&](const std::string& why) {
        ++loot_refused_;
        spdlog::log(level_for(loot_logged_), "[crates] {}: cracked crate loot request refused: {}", name(), why);
        return true;
    };

    const world::WorldActor* actor = registry_->find(loot_actor_);
    if (!actor) {
        loot_actor_ = 0;
        return refuse("the cracked crate is gone");
    }
    const GoodPosition at = checker_.good();
    if (std::hypot(actor->x - at.x, actor->y - at.y) > kInteractRangeCm) {
        loot_actor_ = 0;
        return refuse("the cracked crate is too far");
    }
    if (events.empty() || events.size() > kMaxLootTakes) {
        return refuse(events.empty() ? "no events" : "too many events");
    }
    if (!room_for(4)) return true;

    std::vector<size_t> slots;
    std::string first_why;
    for (const repl::ItemStorageEvent& e : events) {
        if (e.move_source.object.ObjectId != entry->loot_storage_guid.ObjectId || e.move_source.slots.size() != 1) {
            if (first_why.empty()) first_why = "an event names another container";
            continue;
        }
        const repl::StorageEventSlot& s = e.move_source.slots[0];
        if (s.slot < 0 || static_cast<size_t>(s.slot) >= entry->loot.size()) {
            if (first_why.empty()) first_why = "an event names an invalid slot";
            continue;
        }
        const size_t slot = static_cast<size_t>(s.slot);
        if (entry->loot[slot].taken) {
            if (first_why.empty()) first_why = "a stack was taken already";
            continue;
        }
        if (!e.item.has_item ||
            e.item.record_id != static_cast<uint64_t>(entry->loot[slot].item_record_id) ||
            !(e.item.guid == cracked_loot_guid(entry->actor_id, slot))) {
            if (first_why.empty()) first_why = "an event's item does not match the slot";
            continue;
        }
        if (std::find(slots.begin(), slots.end(), slot) != slots.end()) continue;
        slots.push_back(slot);
    }
    if (slots.empty()) return refuse(first_why.empty() ? std::string("no event can be taken") : first_why);

    const content::ContentDb* db = world_->content();
    const int64_t created = crate_now_ms();
    std::vector<bootstrap::LootRemoval> removed;
    items::Outcome all;
    all.ok = true;
    size_t bag_full = 0, crate_held = 0;
    const uint64_t actor_id = entry->actor_id;
    const FIntrepidNetworkGUID container_guid = entry->loot_storage_guid;
    const FIntrepidNetworkGUID actor_guid = actor->actor.guid;
    const std::string crate_guid = entry->crate.crate_guid;
    const std::string dropper_id = entry->crate.dropper_character_id;

    for (const size_t slot : slots) {
        const world::CrackedLootStack* stack = world_->ground_crates()->take_cracked_loot(actor_id, slot);
        if (!stack) continue;
        std::string err;
        const auto rec = db ? db->item(stack->item_record_id, err) : std::nullopt;
        const int32_t max_stack = rec ? std::max(1, rec->max_stack_size) : 1;
        std::vector<svc::InventoryItem> fresh;
        int64_t left = stack->quantity;
        while (left > 0) {
            svc::InventoryItem it;
            it.container = svc::ItemContainer::Backpack;
            it.item_record_id = stack->item_record_id;
            it.instance_guid = fresh_guid();
            for (const svc::InventoryItem& other : fresh) {
                if (other.instance_guid == it.instance_guid) it.instance_guid = fresh_guid();
            }
            it.quantity = static_cast<int32_t>(std::min<int64_t>(left, max_stack));
            it.quality = stack->quality;
            it.durability = stack->durability > 0.0f ? stack->durability : (rec ? rec->max_durability_at(it.quality) : 0.0f);
            it.created_at_ms = stack->created_at_ms >= 1000 ? stack->created_at_ms : created;
            it.origin_node_id = stack->origin_node_id;
            it.custom_data = stack->custom_data;
            left -= it.quantity;
            fresh.push_back(std::move(it));
        }
        const auto crate_info = item_catalog().info(stack->item_record_id);
        const bool is_crate = crate_info && crate_info->cargo_crate() && stack->quantity == 1 && fresh.size() == 1;
        if (is_crate && inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold)) {
            world_->ground_crates()->put_back_cracked_loot(actor_id, slot);
            ++crate_held;
            continue;
        }
        const items::Outcome got = is_crate ? inventory_.grant_cargo(fresh.front(), item_catalog()) : inventory_.grant(std::move(fresh), item_catalog());
        if (!got.ok) {
            world_->ground_crates()->put_back_cracked_loot(actor_id, slot);
            ++bag_full;
            continue;
        }
        svc::InventoryItem shown;
        shown.container = svc::ItemContainer::Backpack;
        shown.item_record_id = stack->item_record_id;
        shown.instance_guid = items::guid_hex(cracked_loot_guid(actor_id, slot));
        shown.quantity = static_cast<int32_t>(std::min<int32_t>(stack->quantity, 1 << 20));
        shown.quality = stack->quality;
        shown.durability = stack->durability;
        shown.created_at_ms = stack->created_at_ms >= 1000 ? stack->created_at_ms : created;
        shown.origin_node_id = stack->origin_node_id;
        shown.custom_data = stack->custom_data;
        removed.push_back({static_cast<int32_t>(slot), items::to_instance(shown, &item_catalog())});
        all.events.insert(all.events.end(), got.events.begin(), got.events.end());
        all.equipment_changed = all.equipment_changed || got.equipment_changed;
        ++loot_taken_;
    }

    if (crate_held > 0) say(conn, world::kCargoFullCallout, now);
    if (bag_full > 0) spdlog::log(level_for(loot_logged_), "[crates] {}: bags full for {} stack(s) of cracked crate {}", name(), bag_full, crate_guid);
    if (removed.empty()) return true;

    // Flag non-dropper looter Combatant on take.
    if (!dropper_id.empty() && dropper_id != character_id_) {
        pvp_mark_flagged(pvp_world_now(now));
        pvp_send_alignments(conn, "looting another player's cracked crate");
    }

    inventory_dirty_ = true;
    inventory_changed_ = true;
    ++items_applied_;
    queue("ClientReceiveStorageEvent (loot)", [container_guid, removed](bootstrap::PlayerBootstrap& pb) { return pb.loot_removed(container_guid, removed); }, conn, /*must_build=*/true);
    std::vector<bootstrap::ItemEvent> adds = item_events_for(all, &item_catalog());
    add_item_toasts(adds, /*removals=*/false);
    for (size_t i = 0; i < adds.size(); i += bootstrap::kMaxEventsPerChain) {
        const std::vector<bootstrap::ItemEvent> part(
            adds.begin() + static_cast<std::ptrdiff_t>(i),
            adds.begin() + static_cast<std::ptrdiff_t>(std::min(adds.size(), i + bootstrap::kMaxEventsPerChain)));
        queue("ClientReceiveStorageEvent", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, conn, /*must_build=*/true);
    }
    if (all.equipment_changed) {
        apply_gear_stats();
        size_t marks = 0;
        for (const items::Event& e : all.events) marks += e.container == svc::ItemContainer::Equipment ? 1 : 0;
        queue_worn_gear(conn, marks);
        note_cargo_crate(all);
        sync_cargo(conn, now);
    }

    if (const world::GroundCrateEntry* updated = world_->ground_crates()->find_by_actor(actor_id)) {
        if (updated->loot_remaining() == 0) {
            queue("ClientRemoveListenerFromStorage", [actor_guid](bootstrap::PlayerBootstrap& pb) { return pb.loot_listener_removed(actor_guid); }, conn, /*must_build=*/true);
            world_->ground_crates()->despawn(crate_guid);
            loot_actor_ = 0;
        } else {
            int top_rarity = 0;
            bool has_equipment = false;
            for (const world::CrackedLootStack& s : updated->loot) {
                if (s.taken) continue;
                top_rarity = std::max(top_rarity, world_->item_rarity_facts(s.item_record_id).rarity_of(s.quality));
                if (items::is_equipment(item_catalog(), s.item_record_id)) has_equipment = true;
            }
            world_->ground_crates()->update_cracked_light(actor_id, top_rarity, has_equipment);
        }
    }
    quest_notified(conn, "LootItem", static_cast<int64_t>(removed.size()), now);
    return true;
}

bool PlayerSession::on_cracked_crate_close_loot(const FIntrepidNetworkGUID& container) {
    if (!world_ || !world_->ground_crates()) return false;
    const world::GroundCrateEntry* entry = world_->ground_crates()->find_by_actor(loot_actor_);
    if (!entry || !entry->cracked) return false;
    if (container.ObjectId != entry->loot_storage_guid.ObjectId) return true;
    loot_actor_ = 0;
    ++loot_closes_;
    spdlog::log(level_for(close_logged_, 20), "[crates] {}: closed loot window of cracked crate {}", name(), entry->crate.crate_guid);
    return true;
}

// ============================================================================
//  Tick driver (async RPC answers + pickup / crowbar break-open channels)
// ============================================================================

void PlayerSession::run_crates(Connection& conn, Clock::time_point now) {
    if (finished_ || failed_ || !world_ || !world_->ground_crates()) return;

    // 1. Poll any in-flight async crate RPC.
    if (crate_pending_) {
        world::CrateJobs* jobs = world_->ground_crates()->jobs();
        world::CrateJobAnswer answer;
        if (!jobs || !jobs->take(crate_pending_->ticket, answer)) return;

        PendingCrateOp op = std::move(*crate_pending_);
        crate_pending_.reset();

        if (op.kind == world::CrateJobKind::Drop) {
            if (answer.status == svc::CallStatus::Ok) {
                const bool drifted = crate_bag_held_ || bags_drifted_since(op.before_bags);
                commit_crate_drop_local(conn, op.crate, now, /*from_db=*/true, drifted, op.saved_effects, op.saved_effects_non_empty);
                jobs->release(character_id_);
                if (drifted) hand_over_inventory("post-crate drop bag update", /*periodic=*/false);
            } else if (answer.undecided) {
                crate_undecided_ = true;
                crate_bag_held_ = false;
                jobs->release(character_id_);
                fail("ground crate drop status is undecided");
            } else {
                const bool need_save = crate_bag_held_ || op.save_before_on_refusal || inventory_dirty_ ||
                                       inventory_changed_ || effects_unsaved() || effects_to_settle();
                crate_bag_held_ = false;
                jobs->release(character_id_);
                say(conn, "Could not drop crate. Please try again.", now);
                spdlog::warn("[crates] {}: DropWorldCrate refused for {} ({}: {})",
                             name(), op.crate.crate_guid, svc::call_status_name(answer.status), answer.reason);
                if (need_save) hand_over_inventory("ground crate drop refused", /*periodic=*/false);
            }
            return;
        }

        if (op.kind == world::CrateJobKind::FetchPersonal) {
            const bool flush_held = crate_bag_held_;
            crate_bag_held_ = false;
            if (op.fetch_purpose == PersonalFetchPurpose::FetchOnly) {
                if (answer.status == svc::CallStatus::Ok) {
                    send_personal_crate_data(conn, op.personal_crate_guid, op.personal_crate_type,
                                             op.personal_crate_record, answer.personal_contents);
                } else {
                    ++personal_crates_refused_;
                    spdlog::warn("[crates] {}: FetchPersonalCrate failed for {} ({}: {})",
                                 name(), op.personal_crate_guid, svc::call_status_name(answer.status), answer.reason);
                }
            } else {
                if (answer.status == svc::CallStatus::Ok) {
                    begin_unpack_personal_crate_with_contents(conn, op.personal_crate_guid,
                                                              op.personal_crate_in_warehouse,
                                                              op.personal_crate_wh_key,
                                                              op.personal_crate_slot,
                                                              answer.personal_contents, now);
                } else {
                    ++personal_crates_refused_;
                    if (room_for(1)) {
                        queue("ClientNotifyCrateUnpackingResult",
                              [](bootstrap::PlayerBootstrap& pb) { return pb.crate_unpacking_result(repl::CrateUnpackResult::Failure); },
                              conn, /*must_build=*/true);
                    }
                    spdlog::warn("[crates] {}: FetchPersonalCrate for unpack failed for {} ({}: {})",
                                 name(), op.personal_crate_guid, svc::call_status_name(answer.status), answer.reason);
                }
            }
            if (flush_held && !crate_pending_) hand_over_inventory("post-crate fetch bag update", /*periodic=*/false);
            return;
        }

        if (op.kind == world::CrateJobKind::PackPersonal || op.kind == world::CrateJobKind::UnpackPersonal) {
            const bool is_pack = (op.kind == world::CrateJobKind::PackPersonal);
            if (answer.status == svc::CallStatus::Ok) {
                const bool drifted = crate_bag_held_ || bags_drifted_since(op.before_bags);
                commit_personal_crate_mutation(conn, is_pack, op.personal_crate_guid,
                                               std::move(op.planned_inventory), std::move(op.planned_warehouse),
                                               op.planned_steps, op.planned_equipment_changed,
                                               now, /*from_db=*/true, drifted, op.saved_effects, op.saved_effects_non_empty);
                jobs->release(character_id_);
                if (drifted) hand_over_inventory("post-personal crate bag update", /*periodic=*/false);
            } else if (answer.undecided) {
                crate_undecided_ = true;
                crate_bag_held_ = false;
                jobs->release(character_id_);
                fail(is_pack ? "personal crate pack status is undecided" : "personal crate unpack status is undecided");
            } else {
                const bool need_save = crate_bag_held_ || op.save_before_on_refusal || inventory_dirty_ ||
                                       inventory_changed_ || effects_unsaved() || effects_to_settle();
                crate_bag_held_ = false;
                jobs->release(character_id_);
                ++personal_crates_refused_;
                if (room_for(1)) {
                    if (is_pack) {
                        queue("ClientNotifyCratePackingResult",
                              [](bootstrap::PlayerBootstrap& pb) { return pb.crate_packing_result(repl::CratePackResult::Failure); },
                              conn, /*must_build=*/true);
                    } else {
                        queue("ClientNotifyCrateUnpackingResult",
                              [](bootstrap::PlayerBootstrap& pb) { return pb.crate_unpacking_result(repl::CrateUnpackResult::Failure); },
                              conn, /*must_build=*/true);
                    }
                }
                spdlog::warn("[crates] {}: {} refused for {} ({}: {})",
                             name(), is_pack ? "PackPersonalCrate" : "UnpackPersonalCrate",
                             op.personal_crate_guid, svc::call_status_name(answer.status), answer.reason);
                if (need_save) hand_over_inventory("personal crate mutation refused", /*periodic=*/false);
            }
            return;
        }

        if (op.kind == world::CrateJobKind::Crack) {
            const bool flush_held = crate_bag_held_;
            crate_bag_held_ = false;
            if (answer.status == svc::CallStatus::Ok && answer.crack_outcome == svc::WorldCrateCrackOutcome::Ok) {
                const svc::WorldCrate cracked = answer.cracked_crate.value_or(op.crate);
                commit_crate_crack_local(conn, cracked, op.crack_actor_id, op.crack_loot_pct, answer.personal_contents, now);
            } else {
                world_->ground_crates()->end_claim(op.crate.crate_guid, character_id_);
                if (answer.status == svc::CallStatus::Ok) {
                    switch (answer.crack_outcome) {
                    case svc::WorldCrateCrackOutcome::NotFound:
                    case svc::WorldCrateCrackOutcome::Expired:
                        world_->ground_crates()->despawn(op.crate.crate_guid);
                        say(conn, "That crate is no longer available.", now);
                        break;
                    case svc::WorldCrateCrackOutcome::LockedToDropper:
                        say(conn, world::kCargoLockedCallout, now);
                        break;
                    default:
                        say(conn, "Could not break open crate. Please try again.", now);
                        break;
                    }
                } else {
                    say(conn, "Could not break open crate. Please try again.", now);
                }
                spdlog::log(level_for(crate_logged_, 40), "[crates] {}: CrackWorldCrate did not crack {} (status={}, outcome={}, reason={})",
                            name(), op.crate.crate_guid, svc::call_status_name(answer.status),
                            static_cast<int>(answer.crack_outcome), answer.reason);
            }
            if (flush_held) hand_over_inventory("post-crate crack bag update", /*periodic=*/false);
            return;
        }

        // Pickup answer.
        if (answer.status == svc::CallStatus::Ok && answer.pickup_outcome == svc::WorldCratePickupOutcome::Ok) {
            const svc::WorldCrate picked = answer.picked_crate.value_or(op.crate);
            const bool drifted = crate_bag_held_ || bags_drifted_since(op.before_bags);
            commit_crate_pickup_local(conn, picked, now, /*from_db=*/true, drifted,
                                      op.saved_effects, op.saved_effects_non_empty);
            jobs->release(character_id_);
            if (drifted) hand_over_inventory("post-crate pickup bag update", /*periodic=*/false);
        } else if (answer.undecided) {
            world_->ground_crates()->end_claim(op.crate.crate_guid, character_id_);
            crate_undecided_ = true;
            crate_bag_held_ = false;
            jobs->release(character_id_);
            fail("ground crate pickup status is undecided");
        } else {
            world_->ground_crates()->end_claim(op.crate.crate_guid, character_id_);
            const bool need_save = crate_bag_held_ || op.save_before_on_refusal || inventory_dirty_ ||
                                   inventory_changed_ || effects_unsaved() || effects_to_settle();
            crate_bag_held_ = false;
            jobs->release(character_id_);

            if (answer.status == svc::CallStatus::Ok) {
                switch (answer.pickup_outcome) {
                case svc::WorldCratePickupOutcome::NotFound:
                case svc::WorldCratePickupOutcome::Expired:
                    world_->ground_crates()->despawn(op.crate.crate_guid);
                    say(conn, "That crate is no longer available.", now);
                    break;
                case svc::WorldCratePickupOutcome::LockedToDropper:
                    say(conn, world::kCargoLockedCallout, now);
                    break;
                case svc::WorldCratePickupOutcome::Conflict:
                    say(conn, world::kCargoFullCallout, now);
                    break;
                default:
                    say(conn, "Could not pick up crate. Please try again.", now);
                    break;
                }
            } else {
                say(conn, "Could not pick up crate. Please try again.", now);
            }
            spdlog::log(level_for(crate_logged_, 40), "[crates] {}: PickupWorldCrate did not claim {} (status={}, outcome={}, reason={})",
                        name(), op.crate.crate_guid, svc::call_status_name(answer.status),
                        static_cast<int>(answer.pickup_outcome), answer.reason);
            if (need_save) hand_over_inventory("ground crate pickup refused", /*periodic=*/false);
        }
        return;
    }

    // 2. Drive any active 1.0 s pickup or 10.0 s crowbar break-open channel.
    if (!crate_channel_.active) return;

    if (dead_) return cancel_crate_pickup(&conn, "player died");
    if (mounted()) return cancel_crate_pickup(&conn, "player mounted");
    if (gather_.node != 0 || foliage_.row != kNoInstance || quick_active() || fishing_.has_value() || sport_.has_value()) {
        return cancel_crate_pickup(&conn, "another channel started");
    }
    if (trade_commit_pending() || trade_undecided_ || guild_war_declare_pending() || world_bags_saving() || !mail_claim_in_flight_.empty() || !market_pending_.empty() || node_bags_in_flight()) {
        return cancel_crate_pickup(&conn, "another inventory action started");
    }
    if (!crate_channel_.cracking && inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold) != nullptr) {
        return cancel_crate_pickup(&conn, "cargo slot is now occupied");
    }
    if (crate_channel_.cracking && crowbar_loot_percent() <= 0.0) {
        return cancel_crate_pickup(&conn, "crowbar unequipped");
    }
    const GoodPosition at = checker_.good();
    if (std::hypot(at.x - crate_channel_.start_x, at.y - crate_channel_.start_y) > world::kPickupChannelDriftCm) {
        return cancel_crate_pickup(&conn, "player moved");
    }

    const world::GroundCrateEntry* entry = world_->ground_crates()->find_by_guid(crate_channel_.crate_guid);
    if (!entry || entry->actor_id != crate_channel_.actor_id) {
        return cancel_crate_pickup(&conn, "crate is gone");
    }
    if (entry->cracked) {
        say(conn, "That crate is no longer available.", now);
        return cancel_crate_pickup(&conn, "crate was already cracked");
    }
    if (entry->claiming) {
        say(conn, "That crate is no longer available.", now);
        return cancel_crate_pickup(&conn, "crate is already being claimed");
    }
    const int64_t now_ms = crate_now_ms();
    if (now_ms >= entry->crate.expires_at_ms) return cancel_crate_pickup(&conn, "crate expired");
    if (crate_channel_.cracking) {
        if (now_ms < entry->crate.public_at_ms) return cancel_crate_pickup(&conn, "crate is still locked");
    } else if (now_ms < entry->crate.public_at_ms && character_id_ != entry->crate.dropper_character_id) {
        return cancel_crate_pickup(&conn, "crate is locked to its dropper");
    }
    if (std::hypot(entry->crate.x - at.x, entry->crate.y - at.y) > world::kPickupRangeCm) {
        return cancel_crate_pickup(&conn, "crate is out of range");
    }

    if (now < crate_channel_.end) return;

    // Channel completed: capture target info, clear channel and ChannelingData, claim locally, and commit.
    const svc::WorldCrate target = entry->crate;
    const uint64_t target_actor_id = entry->actor_id;
    const FIntrepidNetworkGUID actor_guid = crate_channel_.actor_guid;
    const bool cracking = crate_channel_.cracking;
    const double loot_pct = cracking ? crowbar_loot_percent() : 0.0;
    crate_channel_ = {};
    if (actor_guid.ObjectId != 0) {
        send_channeling(conn, crate_channeling_over(actor_guid));
    }

    if (cracking && loot_pct <= 0.0) {
        say(conn, world::kCrowbarRequiredCallout, now);
        return;
    }

    if (!world_->ground_crates()->try_begin_claim(target.crate_guid, character_id_)) {
        say(conn, "That crate is no longer available.", now);
        return;
    }

    world::CrateJobs* jobs = world_->ground_crates()->jobs();
    if (cracking) {
        if (!sink_ || !jobs) {
            const std::vector<svc::PersonalCrateContent> local_rows =
                world_->ground_crates()->local_take_personal_contents(target.crate_guid);
            commit_crate_crack_local(conn, target, target_actor_id, loot_pct, local_rows, now);
            return;
        }
        svc::CrackWorldCrateRequest crack_req;
        crack_req.crate_guid = target.crate_guid;
        crack_req.now_ms = now_ms;

        PendingCrateOp pending;
        pending.kind = world::CrateJobKind::Crack;
        pending.crate = target;
        pending.crack_actor_id = target_actor_id;
        pending.crack_loot_pct = loot_pct;

        const uint64_t ticket = jobs->submit_crack(std::move(crack_req), sink_);
        if (ticket == 0) {
            world_->ground_crates()->end_claim(target.crate_guid, character_id_);
            say(conn, "Could not break open crate. Please try again.", now);
            return;
        }
        pending.ticket = ticket;
        crate_pending_ = std::move(pending);
        return;
    }

    const svc::InventoryItem item = world::inventory_item_of_crate(target);
    items::Inventory after_inv = inventory_;
    items::Outcome planned = after_inv.grant_cargo(item, item_catalog());
    if (!planned.ok) planned = after_inv.restore_cargo(item);
    if (!planned.ok) {
        world_->ground_crates()->end_claim(target.crate_guid, character_id_);
        say(conn, world::kCargoFullCallout, now);
        return;
    }

    if (!sink_ || !jobs) {
        commit_crate_pickup_local(conn, target, now, /*from_db=*/false, /*drifted=*/false,
                                  /*saved_effects=*/false, /*saved_effects_non_empty=*/false);
        return;
    }

    const bool save_effects = effects_unsaved() || effects_to_settle();
    const bool save_before = inventory_changed_ || inventory_dirty_ || crate_bag_held_ || save_effects;
    // Flush any unsaved pre-pickup bag mutations (e.g. clearing an earlier crate from slot 53)
    // before setting crate_pending_, so CharacterSaver drains them prior to PickupWorldCrate's DB check.
    if (inventory_dirty_ || inventory_changed_) {
        hand_over_inventory("flush before crate pickup", /*periodic=*/false);
    }

    svc::PickupWorldCrateRequest req;
    req.character_id = character_id_;
    req.crate_guid = target.crate_guid;
    req.now_ms = now_ms;
    req.bags = capture_crate_bags(after_inv, save_effects);
    const bool effects_non_empty = save_effects && !req.bags.effects.empty();

    PendingCrateOp pending;
    pending.kind = world::CrateJobKind::Pickup;
    pending.crate = target;
    pending.before_bags = capture_crate_bags(inventory_, /*with_effects=*/true);
    pending.save_before_on_refusal = save_before;
    pending.saved_effects = save_effects;
    pending.saved_effects_non_empty = effects_non_empty;

    const uint64_t ticket = jobs->submit_pickup(std::move(req), sink_);
    if (ticket == 0) {
        world_->ground_crates()->end_claim(target.crate_guid, character_id_);
        say(conn, "You cannot pick up that crate right now.", now);
        return;
    }
    pending.ticket = ticket;
    crate_pending_ = std::move(pending);
}

void PlayerSession::register_crates_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerFetchCrateData", [](PlayerSession& s, const RpcContext& c) { s.on_fetch_crate_data(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerPackCrate", [](PlayerSession& s, const RpcContext& c) { s.on_pack_crate(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerUnpackCrate", [](PlayerSession& s, const RpcContext& c) { s.on_unpack_crate(c.conn, c.rpc, c.now); });
}

}}  // namespace aoc::worldd
