// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/aftermath.cpp (see aftermath.h)
// ============================================================================
#include "combat/aftermath.h"

#include "combat/npc_replicator.h"
#include "items/rarity.h"
#include "protocol/repl/value.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace aoc::worldd::combat {

namespace {

std::vector<std::string> tags_of(const std::string& csv) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at < csv.size()) {
        size_t end = csv.find(',', at);
        if (end == std::string::npos) end = csv.size();
        if (end > at) out.push_back(csv.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

}  // namespace

size_t cap_corpse_gear(Rolled& rolled, const std::function<bool(int64_t item)>& equipment_of, stats::SplitMix& rng) {
    if (!equipment_of) return 0;
    std::vector<RolledItem>* const lists[2] = {&rolled.loot, &rolled.direct};
    int64_t units = 0;
    for (const std::vector<RolledItem>* list : lists) {
        for (const RolledItem& it : *list) units += (it.quantity > 0 && equipment_of(it.item)) ? it.quantity : 0;
    }
    if (units <= 1) return static_cast<size_t>(units);
    // the kept unit: one draw, equal chance for every unit, so no table wins by its place in the list and a stack of 2 counts twice
    int64_t keep = static_cast<int64_t>(std::floor(rng.rand_double() * static_cast<double>(units)));
    keep = std::clamp<int64_t>(keep, 0, units - 1);
    for (std::vector<RolledItem>* list : lists) {
        std::vector<RolledItem> left;
        left.reserve(list->size());
        for (RolledItem& it : *list) {
            if (it.quantity <= 0 || !equipment_of(it.item)) {
                left.push_back(it);   // not gear: untouched
            } else if (keep >= 0 && keep < it.quantity) {
                it.quantity = 1;      // the chosen unit's stack, as one item
                left.push_back(it);
                keep = -1;
            } else if (keep >= 0) {
                keep -= it.quantity;  // gear before the chosen unit: dropped
            }                         // (gear after it: dropped)
        }
        *list = std::move(left);
    }
    return static_cast<size_t>(units);
}

TypeCapReport cap_corpse_types(Rolled& rolled, const std::function<LootKind(int64_t item)>& kind_of, stats::SplitMix& rng) {
    TypeCapReport report;
    if (!kind_of) return report;
    std::vector<RolledItem>* const lists[2] = {&rolled.loot, &rolled.direct};
    struct Line {
        int      list;
        size_t   at;
        size_t   kind;   // index into TypeCapReport::choices
    };
    std::vector<Line> lines;
    for (int l = 0; l < 2; ++l) {
        for (size_t i = 0; i < lists[l]->size(); ++i) {
            const RolledItem& it = (*lists[l])[i];
            if (it.quantity <= 0) continue;
            const LootKind k = kind_of(it.item);
            if (k != LootKind::None) lines.push_back({l, i, static_cast<size_t>(k) - 1});
        }
    }
    std::vector<char> drop[2] = {std::vector<char>(rolled.loot.size(), 0), std::vector<char>(rolled.direct.size(), 0)};
    bool any = false;
    for (size_t kind = 0; kind < kLootKinds; ++kind) {
        std::vector<const Line*> mine;
        for (const Line& line : lines) {
            if (line.kind == kind) mine.push_back(&line);
        }
        if (mine.empty()) continue;
        // a choice is a type (the same item, in whatever stacks) or the lines of one container: the two ties join
        std::vector<size_t> label(mine.size());
        for (size_t a = 0; a < label.size(); ++a) label[a] = a;
        const auto find = [&](size_t x) {
            while (label[x] != x) x = label[x] = label[label[x]];
            return x;
        };
        const auto item_of = [&](size_t a) -> const RolledItem& { return (*lists[mine[a]->list])[mine[a]->at]; };
        for (size_t a = 0; a < mine.size(); ++a) {
            for (size_t b = a + 1; b < mine.size(); ++b) {
                const RolledItem& x = item_of(a);
                const RolledItem& y = item_of(b);
                if (x.item == y.item || (x.bundle != 0 && x.bundle == y.bundle)) label[find(b)] = find(a);
            }
        }
        std::vector<size_t> choices;   // the root of each choice, by first appearance
        for (size_t a = 0; a < mine.size(); ++a) {
            const size_t root = find(a);
            if (std::find(choices.begin(), choices.end(), root) == choices.end()) choices.push_back(root);
        }
        report.choices[kind] = choices.size();
        if (choices.size() < 2) continue;
        // one draw, equal chance for every choice, so no table wins by its place in the list
        size_t keep = static_cast<size_t>(std::floor(rng.rand_double() * static_cast<double>(choices.size())));
        keep = std::min(keep, choices.size() - 1);
        for (size_t a = 0; a < mine.size(); ++a) {
            if (find(a) == choices[keep]) continue;
            drop[mine[a]->list][mine[a]->at] = 1;
            any = true;
        }
    }
    if (!any) return report;
    for (int l = 0; l < 2; ++l) {
        std::vector<RolledItem> left;
        left.reserve(lists[l]->size());
        for (size_t i = 0; i < lists[l]->size(); ++i) {
            if (!drop[l][i]) left.push_back((*lists[l])[i]);
        }
        *lists[l] = std::move(left);
    }
    return report;
}

int Aftermath::rarity_of(int64_t item, int quality) const {
    return rarity_of_ ? rarity_of_(item, quality) : items::default_rarity_facts().rarity_of(static_cast<double>(quality));
}

const PoiGear* Aftermath::poi_gear() {
    if (!poi_ || !book_ || !equipment_of_) return nullptr;
    if (!poi_gear_ready_) {
        poi_gear_ready_ = true;
        const PoiGear::LoadReport report = poi_gear_.load(*book_, *poi_, equipment_of_, [this](int64_t item, int quality) { return rarity_of(item, quality); });
        spdlog::info("[loot] point of interest set gear: {} set gear unit(s) ({} table(s), {} item(s)) below {} entry table(s)", report.units, report.leaves, report.items, report.roots);
        for (const std::string& note : report.notes) spdlog::warn("[loot] point of interest set gear: {}", note);
    }
    return poi_gear_.active() ? &poi_gear_ : nullptr;
}

Aftermath::LootLight Aftermath::light_of(const std::vector<LootStack>& stacks) const {
    LootLight light;
    for (const LootStack& s : stacks) {
        if (!s.taken && equipment_of_ && equipment_of_(s.item)) {
            light.has_equipment = true;
            break;
        }
    }
    for (const LootStack& s : stacks) {
        if (s.taken) continue;
        if (light.has_equipment && !(equipment_of_ && equipment_of_(s.item))) continue;
        light.top_rarity = std::max(light.top_rarity, rarity_of(s.item, s.quality));
    }
    return light;
}

void Aftermath::refresh_light(Corpse& c) {
    if (c.remaining() == 0) return;   // an empty corpse is emptied's: TopRarity 7 and the input closed
    const LootLight light = light_of(c.loot);
    if (light.top_rarity == c.top_rarity && light.has_equipment == c.has_equipment) return;
    c.top_rarity = light.top_rarity;
    c.has_equipment = light.has_equipment;
    world::set_loot_light(registry_, c.npc, light.top_rarity, light.has_equipment);
}

Aftermath::Aftermath(world::ActorRegistry& registry, CombatWorld& combat, const RewardBook* book, world::Minter mint, AftermathConfig config)
    : registry_(registry), combat_(combat), book_(book), mint_(std::move(mint)), cfg_(std::move(config)) {
    rng_.state = cfg_.seed * 0x9E3779B97F4A7C15ull + 11;
}

Aftermath::~Aftermath() = default;

void Aftermath::install() {
    combat_.set_death_hook([this](const DeathEvent& d) { on_death(d); });
}

void Aftermath::on_death(const DeathEvent& d) {
    ++stats_.deaths;
    stats_.last_loot_luck = 0;   // (set again when this death rolls loot)
    last_poi_tables_.clear();
    last_zoi_tables_.clear();
    const bool huntable = huntable_ && d.info && huntable_(*d.info);
    if (!cfg_.enabled) {
        // the corpse still goes: nothing more is made of the death
        Corpse c;
        c.npc = d.npc;
        c.died_at = d.at;
        c.close_at = d.at + cfg_.corpse_seconds;
        if (huntable) {   // (a huntable's corpse is hunted, not looted: it stays for the hunt whatever happens to the rewards)
            c.huntable = true;
            c.close_at = d.at + cfg_.hunt_corpse_seconds;
        }
        corpses_[d.npc] = std::move(c);
        return;
    }
    Corpse c;
    c.npc = d.npc;
    c.died_at = d.at;
    c.close_at = d.at + cfg_.corpse_seconds;
    if (huntable) {   // Gathering stage 3: no loot pile, a corpse that waits for the hunter
        c.huntable = true;
        c.close_at = d.at + cfg_.hunt_corpse_seconds;
    }
    // (the Nodes 1 test of 2026-10-10: the death and loot lines had an empty creature name) the creature's name, else its Blueprint's
    c.name = d.info && !d.info->name.empty() ? d.info->name : d.blueprint;
    // what the logs call it (the name above is what the corpse and the client keep): a creature that names itself keeps its own name, else the name the game shows for it
    const bool plain = c.name == d.blueprint;
    const std::string display = plain ? combat_.shown_name(d.npc, d.archetype, d.blueprint) : std::string();
    const std::string shown = display.empty() ? c.name : display;
    const std::string log_label = plain ? combat_.log_name(d.npc, d.archetype, d.blueprint) : c.name;
    std::string looter_note;   // for the death line: the highest looter's level, the level gap and the data's Loot_Falloff
    std::string roll_note;     // ... and what the rarity rolls did (item rarities, step 1)
    std::string poi_note;      // ... and the reward tables of the point of interest it died in
    std::string zoi_note;      // ... and the reward tables of the zone of influence it died in
    std::string poi_gear_note; // ... and the point's set gear rule, when it governed the kill
    std::string gear_note;     // ... and the corpse gear cap, when it took gear out
    std::string type_note;     // ... and the corpse type cap, when it took types out

    // who fought it and is here to be rewarded
    std::vector<PlayerPort*> fighters;
    if (d.gm) {
        // a game master's kill: nobody fought it, so every player in the world may take its loot, and nobody is given experience
        fighters = combat_.players();
    } else {
        if (const auto killer = combat_.find_player(d.killer)) fighters.push_back(killer);
        for (const uint64_t id : d.attackers) {
            PlayerPort* p = combat_.find_player(id);
            if (p && std::find(fighters.begin(), fighters.end(), p) == fighters.end()) fighters.push_back(p);
        }
    }
    // who gets the corpse: asked once, before the roll, of a kill that rolls loot (not a game master's, not a huntable's) that somebody fought.  Without a hook, or when it answers
    // nothing, every fighter has a right; a side keeps the right of its winners and of the takers it names, and the other fighters keep their experience and nothing else.
    std::vector<PlayerPort*> winners = fighters;
    std::optional<LootSide> side;
    if (loot_side_ && !d.gm && !huntable && !fighters.empty()) {
        LootDeath told;
        told.npc = d.npc;
        told.at = d.at;
        told.x = d.position.x;
        told.y = d.position.y;
        const auto tell = [&](PlayerPort* p, double damage) {
            LootFighter f;
            f.pawn = p->actor_id();
            f.guid = p->character_guid();
            f.group = p->group_key();
            f.damage = damage;
            f.killing_blow = p->actor_id() == d.killer;
            told.fighters.push_back(f);
        };
        for (const auto& [id, damage] : d.damage) {   // the order of the first hit that did damage
            const auto at = std::find_if(fighters.begin(), fighters.end(), [id = id](PlayerPort* p) { return p->actor_id() == id; });
            if (at != fighters.end()) tell(*at, damage);
        }
        for (PlayerPort* p : fighters) {
            const bool told_already = std::any_of(told.fighters.begin(), told.fighters.end(), [p](const LootFighter& f) { return f.pawn == p->actor_id(); });
            if (!told_already) tell(p, 0.0);
        }
        side = loot_side_(told);
        if (side) {
            winners.clear();
            for (PlayerPort* p : fighters) {
                if (std::find(side->winners.begin(), side->winners.end(), p->actor_id()) != side->winners.end()) winners.push_back(p);
            }
            if (winners.empty()) {   // (a side that names nobody who fought is not believed)
                spdlog::warn("[loot] the loot-sharing hook named no winner among the {} fighter(s) of a kill: every fighter has a right", fighters.size());
                side.reset();
                winners = fighters;
            }
        }
    }
    for (PlayerPort* p : winners) c.rights.insert(p->actor_id());
    if (side) {
        for (const LootTaker& t : side->takers) c.rights.insert(t.pawn);
    }

    // the respawn: from the death, not from the corpse's closing
    if (d.info) schedule_respawn(*d.info, d.at, d.npc);
// C.Y.B and C-O-A

    if (book_ && (!fighters.empty() || d.gm)) {
        Fighter* npc = combat_.fighter_of(d.npc);
        std::string err;
        std::unique_ptr<stats::CharacterStats::Evaluation> ev = npc ? npc->stats().evaluation({}, err) : nullptr;
        if (ev) {
            std::vector<std::string> tags = d.motion ? tags_of(d.motion->tags) : std::vector<std::string>{};
            double max_level = 1;
            for (PlayerPort* p : winners) max_level = std::max<double>(max_level, p->fighter().level());   // (the loot is rolled for the highest level of the side that gets the corpse)
            // ... and for the average Luck of the same players (GetPlayerLootAvgLuck): those who only fought and have no right to the corpse do not count, nor does anyone who left (they are not in the
            // lists); a game master's kill is rolled for nobody's Luck, as it is for nobody's level
            double avg_luck = 0;
            if (!d.gm && !winners.empty()) {
                for (PlayerPort* p : winners) {
                    const double luck = p->loot_luck();
                    if (std::isfinite(luck)) avg_luck += luck;
                }
                avg_luck /= static_cast<double>(winners.size());
            }
            if (d.gm) max_level = std::max(1, d.level);   // rolled as for a player of the creature's own level: no level gap takes anything off
            RollContext ctx;
            ctx.npc = ev.get();
            ctx.npc_tags = &tags;
            ctx.loot_max_level = max_level;
            ctx.avg_luck = avg_luck;
            stats_.last_loot_luck = ctx.avg_luck;   // (what the roll below is given)
            ctx.chance_mult = cfg_.loot_chance_mult;
            ctx.rarity_boost = cfg_.loot_rarity_boost;
            ctx.rng = &rng_;
            ctx.single_pick = true;   // a mob's kill: every selecting table and container picks one element (a game master's kill too)
            // Loot_Falloff is 1 for a gap of 0 to 9 levels and 0 from 10 (the reward tables' own, settled against retail 2026-10-08): said on the line so a drop that did not come can be read
            const int gap = static_cast<int>(std::lround(std::fabs(max_level - static_cast<double>(d.level))));
            looter_note = ", looter level " + std::to_string(static_cast<int>(std::lround(max_level))) + " (" + std::to_string(gap) + " level" + (gap == 1 ? "" : "s") + " apart: Loot_Falloff " +
                          (gap >= 10 ? "0, no gear, recipe or Glint loot" : "1") + ")" + (cfg_.loot_chance_mult != 1.0 ? ", loot chances x" + std::to_string(cfg_.loot_chance_mult).substr(0, 5) : std::string());
            if (avg_luck != 0.0) {   // the data's loot chances grow by (1 + this)
                char luck_text[48];
                std::snprintf(luck_text, sizeof luck_text, ", the looters' average Luck %.4f", avg_luck);
                looter_note += luck_text;
            }
            if (d.gm) looter_note = ", a game master's kill, rolled as for a player of the creature's own level" + (cfg_.loot_chance_mult != 1.0 ? ", loot chances x" + std::to_string(cfg_.loot_chance_mult).substr(0, 5) : std::string());
            if (cfg_.loot_rarity_boost != 1.0) {   // the test boost of the rarity rolls (worldd --loot-rarity-boost): said on every kill's line
                char boost[32];
                std::snprintf(boost, sizeof boost, "%g", cfg_.loot_rarity_boost);
                looter_note += std::string(", rarity odds x") + boost + " (test boost)";
            }
            int64_t kill_zoi = 0;
            if (nodes_) {
                // the zone of influence where it died: its biome and node answer the tables' node reads; its guid names the zone's reward tables
                const world::NodeSite site = nodes_->node_at(d.position.x, d.position.y);
                ctx.nodes = nodes_;
                ctx.node = site.node_rank;
                ctx.biome = site.biome;
                kill_zoi = site.zoi_guid;
            }
            const bool summon = combat_.is_minion(d.npc) || combat_.is_pet(d.npc);   // (a creature another brought keeps whatever its own Blueprint names, empty for the Frost Spiderlings and the Summoner's pets, and never rolls a point of interest's or a zone of influence's tables)
            std::vector<int64_t> roots;
            std::vector<PoiRewards::Hit> hits;   // the entries of the points of interest the creature took (see below)
            if (d.motion) roots = d.motion->rewards;
            if (d.info) roots.insert(roots.end(), d.info->loot_tables.begin(), d.info->loot_tables.end());
            // Where it died decides more tables.  Each point of interest whose box holds the death point (absolute cm, x, y and z) and the zone of influence that holds it
            // add the table of each entry whose expression the creature's tags satisfy: its spawn's, its Blueprint's GameplayTags and its actor Tags.  (ctx.npc_tags, what
            // the tables' own predicates read, stays as it was.)  A creature another brought (a minion or a pet) never takes those tables.
            const bool in_poi = poi_ && poi_->inside_any(d.position.x, d.position.y, d.position.z);
            const bool in_zoi = zoi_ && kill_zoi != 0 && zoi_->has_zoi(kill_zoi);
            if (!summon && (in_poi || in_zoi)) {
                std::vector<std::string> mob_tags = tags;
                if (d.info) mob_tags.insert(mob_tags.end(), d.info->spawn_tags.begin(), d.info->spawn_tags.end());
                if (d.motion) {
                    for (std::string& t : tags_of(d.motion->gameplay_tags)) mob_tags.push_back(std::move(t));
                }
                if (in_poi) {
                    const size_t before = roots.size();
                    if (const size_t added = poi_->add_tables(d.position.x, d.position.y, d.position.z, mob_tags, roots, &hits); added > 0) {
                        last_poi_tables_.assign(roots.begin() + static_cast<std::ptrdiff_t>(before), roots.end());
                        stats_.poi_tables += added;
                        for (const PoiRewards::Hit& h : hits) {
                            std::string names;
                            for (const int64_t t : h.tables) {
                                const content::LootTable* table = book_->table(t);
                                names += (names.empty() ? "" : ", ") + (table && !table->name.empty() ? table->name : "table " + std::to_string(t));
                            }
                            poi_note += ", point of interest " + h.poi->name + ": " + std::to_string(h.tables.size()) + " table(s) " + names;
                        }
                    }
                }
                if (in_zoi) {
                    const size_t before = roots.size();
                    std::string zoi_name;
                    std::vector<int64_t> zoi_tables;
                    if (const size_t added = zoi_->add_tables(kill_zoi, mob_tags, roots, &zoi_name, &zoi_tables); added > 0) {
                        last_zoi_tables_.assign(roots.begin() + static_cast<std::ptrdiff_t>(before), roots.end());
                        stats_.zoi_tables += added;
                        std::string names;
                        for (const int64_t t : zoi_tables) {
                            const content::LootTable* table = book_->table(t);
                            names += (names.empty() ? "" : ", ") + (table && !table->name.empty() ? table->name : "table " + std::to_string(t));
                        }
                        zoi_note += ", zone of influence " + zoi_name + ": " + std::to_string(zoi_tables.size()) + " table(s) " + names;
                    }
                }
            }
            ctx.player_level = max_level;
            // a creature of a point of interest's set gear (combat/poi_gear.h) drops no generic gear and, once in a while, its point's own set gear, at the owner's rates; any other kill is rolled as always
            PoiGear::Outcome gear_out;
            const PoiGear* const set_gear = (hits.empty() || huntable) ? nullptr : poi_gear();
            Rolled rolled = set_gear ? set_gear->roll(*book_, ctx, roots, hits, poi_gear_falloff(gap), gear_out) : book_->roll(roots, ctx);   // (the same level gap as Loot_Falloff above: the set roll keeps the data's)
            if (gear_out.qualified) {
                ++stats_.poi_gear_kills;
                stats_.poi_gear_drops += gear_out.dropped ? 1 : 0;
                stats_.generic_gear_removed += gear_out.removed;
                poi_gear_note = gear_out.note(name_of_);
            }
            if (huntable) {   // the kill's experience stays; its items (the Glint certificates, the Bezoar roll) are not dropped: the corpse's reward is the hunt's
                rolled.loot.clear();
                rolled.direct.clear();
            }
            // a corpse holds at most ONE gear item (the owner, 2026-11-30: "cap gear at one"): the tables can still give several (two certification tiers, a named creature's own gear and a BaseLoot table's,
            // a point of interest's gear on top), so one gear unit is kept, chosen with the kill's own rng; recipes, materials and Glint are not touched
            if (equipment_of_) {
                const size_t gear_units = cap_corpse_gear(rolled, equipment_of_, rng_);
                if (gear_units > 1) {
                    ++stats_.gear_capped;
                    gear_note = ", gear cap: kept 1 of " + std::to_string(gear_units) + " gear items";
                }
            } else if (!no_equipment_logged_) {
                no_equipment_logged_ = true;
                spdlog::warn("[loot] no equipment test is set: the corpse gear cap is off and a corpse keeps every gear item its tables give");
            }
            // ... and at most ONE type of an emblem, ONE of a material and ONE of a recipe (the owner: "1 emblem type, 1 piece of gear, 1 type of material (unless explicitly said otherwise)"); a container that
            // itself lists several types is one choice and stays whole; Glint and the other items are not touched
            if (loot_kind_of_) {
                const TypeCapReport capped = cap_corpse_types(rolled, loot_kind_of_, rng_);
                if (capped.acted()) {
                    ++stats_.types_capped;
                    for (size_t kind = 0; kind < kLootKinds; ++kind) {
                        if (capped.choices[kind] > 1) type_note += ", type cap: kept 1 of " + std::to_string(capped.choices[kind]) + " " + loot_kind_name(static_cast<LootKind>(kind + 1)) + " types";
                    }
                }
            } else if (!no_loot_kind_logged_) {
                no_loot_kind_logged_ = true;
                spdlog::warn("[loot] no kind test is set: the corpse type cap is off and a corpse keeps every type of emblem, material and recipe its tables give");
            }
            // what the rarity rolls did, for the death line: the creature's elite rank (a gear roll adds 2 per rank), the qualities rolled, and the Common outcomes the test boost threw back
            if (rolled.quality_rolls > 0 || rolled.quality_failures > 0) {
                roll_note = ", " + std::to_string(rolled.quality_rolls) + " quality roll(s) at elite rank " + std::to_string(static_cast<int>(std::lround(npc->stats().npc().elite_rank))) +
                            (rolled.boost_redraws > 0 ? " (" + std::to_string(rolled.boost_redraws) + " Common outcome(s) thrown back by the rarity boost)" : std::string()) +
                            (rolled.quality_failures > 0 ? ", " + std::to_string(rolled.quality_failures) + " quality formula(s) did not run" : std::string());
            }
            // the loot: a stack has the quality its variation rolled (a gear or a resource drop), else the item record's default (a Glint tier keeps its 1, 21 or 41)
            std::vector<LootStack> stacks;
            for (const std::vector<RolledItem>* list : {&rolled.loot, &rolled.direct}) {
                for (const RolledItem& it : *list) {
                    LootStack s;
                    s.item = it.item;
                    s.variation = it.variation;
                    s.quantity = it.quantity;
                    s.quality = it.quality > 0 ? std::clamp(it.quality, items::kMinQuality, items::kMaxQuality) : (quality_of_ ? std::max(1, quality_of_(it.item)) : 1);
                    stacks.push_back(s);
                }
            }
            if (currencies_ && !stacks.empty()) {
                // Glint tiers: the rolled Glint of a currency tier is summed and paid in its kinds, the biggest first, each under its rate; the other stacks stay where they are
                std::vector<items::CurrencyLine> lines;
                lines.reserve(stacks.size());
                for (const LootStack& s : stacks) lines.push_back({s.item, s.quantity});
                const items::CompressedLines split = currencies_->compress(lines);
                if (split.changed) {
                    std::vector<LootStack> paid;
                    paid.reserve(split.lines.size());
                    for (const items::CompressedLines::Line& l : split.lines) {
                        if (l.from >= 0) {
                            paid.push_back(stacks[static_cast<size_t>(l.from)]);
                            continue;
                        }
                        LootStack s;
                        s.item = l.item;
                        s.quantity = l.quantity;
                        s.quality = quality_of_ ? std::max(1, quality_of_(l.item)) : 1;
                        paid.push_back(s);
                    }
                    stacks = std::move(paid);
                }
            }
            if (!stacks.empty() && !fighters.empty()) {
                const LootLight light = light_of(stacks);
                // whose each stack is: the side's rules, now that the stacks are known (once, inside the death)
                LootAllotment allotment;
                if (side && side->allot) {
                    std::vector<LootStackFacts> facts;
                    facts.reserve(stacks.size());
                    for (const LootStack& s : stacks) facts.push_back({rarity_of(s.item, s.quality), currencies_ != nullptr && currencies_->kind_of(s.item) != nullptr});
                    allotment = side->allot(facts);
                    for (size_t i = 0; i < stacks.size() && i < allotment.claims.size(); ++i) stacks[i].claim = allotment.claims[i];
                    for (size_t i = 0; i < stacks.size() && i < allotment.rolls.size(); ++i) stacks[i].roll = allotment.rolls[i];
                }
                // the corpse is offered to the one the allotment names first (the member whose turn it is), then the winners, then the takers who did not fight
                std::vector<protocol::repl::GuidValue> guids;
                const auto offer = [&guids](const std::array<uint32_t, 4>& w) {
                    const protocol::repl::GuidValue g{w[0], w[1], w[2], w[3]};
                    if (std::find(guids.begin(), guids.end(), g) == guids.end()) guids.push_back(g);
                };
                if (allotment.first != std::array<uint32_t, 4>{}) offer(allotment.first);
                for (PlayerPort* p : winners) offer(p->character_guid());
                if (side) {
                    for (const LootTaker& t : side->takers) offer(t.guid);
                }
                std::string why;
                const auto parts = world::add_loot(registry_, d.npc, mint_, guids.front(), guids, light.top_rarity, light.has_equipment, why);
                if (parts) {
                    c.parts = *parts;
                    c.loot = std::move(stacks);
                    c.top_rarity = light.top_rarity;
                    c.has_equipment = light.has_equipment;
                    c.close_at = d.at + cfg_.loot_corpse_seconds;
                    c.share.rules = allotment.rules;   // (the rules of the death and the members who share the corpse: a roll asks them, whatever the group does later)
                    c.share.members.assign(allotment.sharers.begin(), allotment.sharers.end());
                    ++stats_.corpses_with_loot;
                    stats_.loot_stacks += c.loot.size();
                } else {
                    spdlog::warn("[loot] {} ({}) died with {} stack(s) of loot but its corpse takes no components: {}", shown, d.blueprint, stacks.size(), why);
                }
            } else if (!stacks.empty() && d.gm) {
                // a game master's kill with nobody in the world to take it: the roll stays on the corpse (the log and Inspect say what it holds), but it gets no loot components
                c.loot = std::move(stacks);
            }
            // the experience: each fighter's own decay (a game master's kill gives none)
            for (PlayerPort* p : fighters) {
                if (d.gm) break;
                ctx.player_level = p->fighter().level();
                KillReward kr;
                kr.npc = d.npc;
                kr.name = c.name;
                kr.shown = log_label;
                kr.blueprint = d.blueprint;
                kr.level = d.level;
                kr.instance = d.info ? d.info->instance_guid : 0;
                kr.elite = static_cast<int>(std::lround(npc->stats().npc().elite_rank));
                for (const RolledXp& x : rolled.xp) {
                    const int64_t amount = book_->xp_for(x.amount, ctx);
                    if (x.type == "Adventuring") kr.adventuring_xp += amount;
                    else if (x.type == "Weapon") kr.weapon_xp += amount;
                    else if (x.type == "NodeActivity") kr.node_xp += amount;
                }
                kr.loot = c.parts.has_value() && std::find(winners.begin(), winners.end(), p) != winners.end();   // ("there is loot" is for the side that may take it)
                p->receive_kill(kr, d.at);
                stats_.xp_awarded += static_cast<uint64_t>(std::max<int64_t>(0, kr.adventuring_xp));
            }
        } else {
            spdlog::debug("[loot] {} has no stats to roll its rewards with: {}", d.blueprint, err);
        }
    }
    std::string listing;
    for (const LootStack& s : c.loot) {
        const std::string n = name_of_ ? name_of_(s.item) : std::string();
        // each stack names its quality and the rarity the client shows for it (a Glint tier is always its colour)
        listing += (listing.empty() ? "" : ", ") + (n.empty() ? "item " + std::to_string(s.item) : n) + " x" + std::to_string(s.quantity) + " q" + std::to_string(s.quality) + " " +
                 std::string(items::rarity_name(rarity_of(s.item, s.quality)));
    }
    const std::string who = d.gm ? std::to_string(fighters.size()) + " player(s) in the world may take its loot" : std::to_string(fighters.size()) + " fought it" + (side ? side->note : std::string());
    spdlog::info("[loot] {} ({}, level {}) died: {}{}{}{}{}{}{}{}, {} stack(s) of loot{}{}{}, closes in {:.0f} s{}{}", shown, d.blueprint, d.level, who, looter_note, roll_note, poi_note, zoi_note, poi_gear_note, gear_note, type_note, c.loot.size(),
                 listing.empty() ? "" : " (", listing, listing.empty() ? "" : ")", c.close_at - d.at, respawns_.empty() ? "" : "; its spawn point refills it",
                 huntable ? "; a huntable: its corpse is hunted with a Bow (no loot)" : "");
    corpses_[d.npc] = std::move(c);
}

bool Aftermath::refills(const world::NpcInfo& info) const {
    return cfg_.respawn && respawner_ && info.spawn_ref != 0 && info.respawn_rule != "NoRespawn";
}

double Aftermath::respawn_delay(const world::NpcInfo& info) {
    if (!refills(info)) return 0.0;
    const double base = info.respawn_seconds > 0 ? info.respawn_seconds : cfg_.default_respawn_seconds;
    const double var = std::max(0.0, info.respawn_variance);
    return std::max(cfg_.min_respawn_seconds, base + var * (2.0 * rng_.rand_double() - 1.0));
}

void Aftermath::schedule_respawn(const world::NpcInfo& info, double at, uint64_t npc) {
    if (!refills(info)) return;
    respawns_.push_back({at + respawn_delay(info), info.spawn_ref, npc});
}

double Aftermath::respawn_in(uint64_t npc, double now) const {
    if (npc == 0) return 0.0;
    for (const Respawn& r : respawns_) {
        if (r.npc == npc) return std::max(0.0, r.at - now);
    }
    return 0.0;
}

uint64_t Aftermath::respawn_now(uint64_t npc, double now) {
    if (npc == 0 || !respawner_) return 0;
    for (auto it = respawns_.begin(); it != respawns_.end(); ++it) {
        if (it->npc != npc) continue;
        const uint32_t ref = it->spawn_ref;
        respawns_.erase(it);
        const uint64_t made = respawner_(ref, now);
        if (made != 0) ++stats_.respawns;
        return made;
    }
    return 0;
}

bool Aftermath::despawn(uint64_t npc, double now, bool refill, double* seconds) {
    if (seconds) *seconds = 0.0;
    const world::WorldActor* a = registry_.find(npc);
    if (!a) return false;
    const world::NpcInfo info = a->npc;   // (a copy: the actor goes)
    const bool waiting = respawn_in(npc, now) > 0.0 || std::any_of(respawns_.begin(), respawns_.end(), [&](const Respawn& r) { return r.npc == npc; });
    corpses_.erase(npc);
    registry_.remove(npc);   // every connection that holds it closes the channel (Destroyed)
    combat_.forget(npc);
    if (refill && !waiting) schedule_respawn(info, now, npc);
    if (seconds) *seconds = respawn_in(npc, now);
    return true;
}

void Aftermath::tick(double now) {
    for (const loot::RollStack& gone : rolls_.expire(now)) {   // a roll that no player was there to end: its stack is free again
        const auto at = corpses_.find(gone.corpse);
        if (at == corpses_.end() || gone.slot >= at->second.loot.size()) continue;
        LootStack& s = at->second.loot[gone.slot];
        s.rolling = false;
        s.roll = 0;
        at->second.close_at = std::max(at->second.close_at, now + loot::kHolderSeconds);
    }
    for (auto it = corpses_.begin(); it != corpses_.end();) {
        if (now >= it->second.close_at && it->second.living) {
            it = corpses_.erase(it);   // (a hunt nobody ended: the creature is alive, it stays; only its record goes)
        } else if (now >= it->second.close_at && rolls_.open_on(it->first)) {
            ++it;   // (a roll is open on a stack of it: the corpse waits for it)
        } else if (now >= it->second.close_at) {
            const uint64_t id = it->first;
            it = corpses_.erase(it);
            registry_.remove(id);   // every connection that holds it closes the channel (Destroyed)
            combat_.forget(id);
            ++stats_.corpses_closed;
        } else {
            ++it;
        }
    }
    for (auto it = respawns_.begin(); it != respawns_.end();) {
        if (now >= it->at) {
            const uint32_t ref = it->spawn_ref;
            it = respawns_.erase(it);
            if (respawner_ && respawner_(ref, now) != 0) ++stats_.respawns;
        } else {
            ++it;
        }
    }
}

const Corpse* Aftermath::land_catch(uint64_t npc, const std::string& name, std::vector<LootStack> stacks, uint64_t fisher_pawn, const protocol::repl::GuidValue& fisher, double now,
                                     std::string& error) {
    error.clear();
    const world::WorldActor* a = registry_.find(npc);
    if (!a || a->kind != world::ActorKind::SportFish) {
        error = "the actor is no sport fish";
        return nullptr;
    }
    if (corpses_.count(npc)) {
        error = "the fish is a catch already";
        return nullptr;
    }
    Corpse c;
    c.npc = npc;
    c.name = name;
    c.died_at = now;
    c.close_at = now + cfg_.corpse_seconds;
    c.rights.insert(fisher_pawn);
    if (!stacks.empty()) {
        const LootLight light = light_of(stacks);
        const auto parts = world::add_loot(registry_, npc, mint_, fisher, {fisher}, light.top_rarity, light.has_equipment, error);
        if (!parts) return nullptr;
        c.parts = *parts;
        c.loot = std::move(stacks);
        c.top_rarity = light.top_rarity;
        c.has_equipment = light.has_equipment;
        c.close_at = now + cfg_.loot_corpse_seconds;
        ++stats_.corpses_with_loot;
        stats_.loot_stacks += c.loot.size();
    }
    write_stat(registry_, npc, content::kGuidHealth, 0.0f);
    write_combat(registry_, npc, false, true, 0);
    std::string listing;
    for (const LootStack& s : c.loot) {
        const std::string n = name_of_ ? name_of_(s.item) : std::string();
        listing += (listing.empty() ? "" : ", ") + (n.empty() ? "item " + std::to_string(s.item) : n) + " x" + std::to_string(s.quantity);
    }
    spdlog::info("[loot] {} was landed: {} stack(s) of loot for its fisher{}{}{}, closes in {:.0f} s", name, c.loot.size(), listing.empty() ? "" : " (", listing, listing.empty() ? "" : ")", c.close_at - now);
    return &(corpses_[npc] = std::move(c));
}

const Corpse* Aftermath::corpse_of(uint64_t npc) const {
    const auto it = corpses_.find(npc);
    return it == corpses_.end() ? nullptr : &it->second;
}

const Corpse* Aftermath::corpse_by_interactable(uint64_t object_id) const {
    for (const auto& [id, c] : corpses_) {
        if (c.parts && c.parts->interactable == object_id) return &c;
    }
    return nullptr;
}

const LootStack* Aftermath::take(uint64_t npc, size_t slot) {
    const auto it = corpses_.find(npc);
    if (it == corpses_.end() || slot >= it->second.loot.size() || it->second.loot[slot].taken) return nullptr;
    it->second.loot[slot].taken = true;
    ++stats_.loot_taken;
    refresh_light(it->second);
    return &it->second.loot[slot];
}

void Aftermath::put_back(uint64_t npc, size_t slot) {
    const auto it = corpses_.find(npc);
    if (it == corpses_.end() || slot >= it->second.loot.size() || !it->second.loot[slot].taken) return;
    it->second.loot[slot].taken = false;
    if (stats_.loot_taken > 0) --stats_.loot_taken;
    refresh_light(it->second);
}
// Cyb captures, C O A code

uint64_t Aftermath::drop_pile(double x, double y, double z, const protocol::repl::GuidValue& owner, const std::string& name, std::vector<LootStack> stacks, double now,
                              std::string& error, bool item_drop) {
    if (stacks.empty()) return 0;
    const LootLight light = light_of(stacks);
    const auto pile = world::add_pile(registry_, mint_, x, y, z, owner, name, {owner}, light.top_rarity, light.has_equipment, error, item_drop);
    if (!pile) return 0;
    Corpse c;
    c.npc = pile->actor;
    c.name = item_drop ? "Dropped loot" : name + "'s pile";
    c.died_at = now;
    c.close_at = now + cfg_.pile_seconds;
    c.loot = std::move(stacks);
    c.parts = pile->parts;
    c.top_rarity = light.top_rarity;
    c.has_equipment = light.has_equipment;
    c.is_pile = true;
    corpses_[c.npc] = std::move(c);
    ++stats_.piles;
    return pile->actor;
}

bool Aftermath::hunt_started(uint64_t npc, double now, double seconds) {
    auto it = corpses_.find(npc);
    if (it == corpses_.end()) {
        // a huntable creature that is alive: hunted as it stands
        const world::WorldActor* a = registry_.find(npc);
        if (!a || a->kind != world::ActorKind::Npc || !huntable_ || !huntable_(a->npc)) return false;
        Corpse c;
        c.npc = npc;
        c.name = a->npc.name;
        c.died_at = now;
        c.close_at = now + seconds + 5.0;
        c.huntable = true;
        c.living = true;
        corpses_[npc] = std::move(c);
        return true;
    }
    if (!it->second.huntable) return false;
    it->second.close_at = std::max(it->second.close_at, now + seconds + 5.0);   // the channel is never cut short by the corpse going
    return true;
}

void Aftermath::hunt_cancelled(uint64_t npc) {
    const auto it = corpses_.find(npc);
    if (it != corpses_.end() && it->second.living) corpses_.erase(it);
}

bool Aftermath::hunt_done(uint64_t npc, double now) {
    auto it = corpses_.find(npc);
    // a completion that comes more than 5 s after the channel's end (a stall) finds no record: a huntable creature that still stands is hunted as it stands, so that it still dies and is removed
    if (it == corpses_.end() && hunt_started(npc, now, 0.0)) it = corpses_.find(npc);
    if (it == corpses_.end() || !it->second.huntable) return false;
    Corpse& c = it->second;
    if (c.living) {   // the hunt is the creature's end: it dies for its clients with the done update, and its spawn point refills it
        c.living = false;
        c.died_at = now;
        if (const world::WorldActor* a = registry_.find(npc)) schedule_respawn(a->npc, now, npc);
    }
    c.hunted = true;
    c.close_at = std::min(c.close_at, now + cfg_.hunt_done_seconds);
    return true;
}

void Aftermath::keep_open(uint64_t npc, double until) {
    const auto it = corpses_.find(npc);
    if (it != corpses_.end()) it->second.close_at = std::max(it->second.close_at, until);
}

bool Aftermath::begin_roll(loot::Roll roll, double now) {
    const loot::RollStack where = roll.stack();
    const auto it = corpses_.find(where.corpse);
    if (it == corpses_.end() || where.slot >= it->second.loot.size()) return false;
    Corpse& c = it->second;
    if (!c.to_roll(where.slot, now) || c.loot[where.slot].rolling || rolls_.find(where.corpse, where.slot) != nullptr) return false;
    c.loot[where.slot].rolling = true;
    c.close_at = std::max(c.close_at, roll.deadline());   // (the tick holds a corpse with an open roll back anyway; this keeps its time honest)
    rolls_.add(std::move(roll));
    return true;
}

void Aftermath::end_roll(uint64_t npc, size_t slot, RollEnd how, const std::array<uint32_t, 4>& winner, double now) {
    rolls_.erase(npc, slot);
    const auto it = corpses_.find(npc);
    if (it == corpses_.end() || slot >= it->second.loot.size()) return;
    Corpse& c = it->second;
    LootStack& s = c.loot[slot];
    s.rolling = false;
    s.roll = 0;   // (a stack is rolled for once: whatever came of it, it is not rolled for again)
    if (how == RollEnd::Won) return;   // (the winner's take of it was made by take(); nothing is left of it to hold)
    if (how == RollEnd::Kept) {
        s.claim.holder = winner;
        s.claim.free_at = loot::kNever;
        s.claim.kept = true;
    } else {
        s.claim = loot::Claim{};
    }
    c.close_at = std::max(c.close_at, now + loot::kHolderSeconds);   // (a stack that stays in the corpse keeps it at least 60 s from the roll's end)
}

void Aftermath::emptied(uint64_t npc, double now) {
    const auto it = corpses_.find(npc);
    if (it == corpses_.end() || it->second.emptied) return;
    Corpse& c = it->second;
    c.emptied = true;
    world::empty_loot(registry_, npc);
    c.close_at = std::min(c.close_at, now + cfg_.emptied_seconds);
}

}  // namespace aoc::worldd::combat
