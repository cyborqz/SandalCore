// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_market_db.cpp: compiled MarketDb test double for
//  Marketplace and node-guard area-session TUs
// ============================================================================
#include "area_session_market_helpers.h"

MarketDb::MarketDb() = default;
MarketDb::~MarketDb() = default;

std::chrono::milliseconds MarketDb::retry_delay() const { return std::chrono::milliseconds(1); }
bool MarketDb::character_busy(const std::string&) const { return false; }

std::string MarketDb::fresh() {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%032llx", static_cast<unsigned long long>(0xfa00000000ull + next_id++));
    return buf;
}

std::string MarketDb::seed_listing(const std::string& seller, const std::string& seller_name, int64_t node, int64_t record, int32_t quantity, int64_t price, int64_t expires_in_ms,
                                   int64_t issued_ago_ms, int32_t quality) {
    std::lock_guard<std::mutex> lock(mu);
    market_db::Row row;
    row.l.id = fresh();
    row.l.seller_id = seller;
    row.l.seller_name = seller_name;
    row.l.node = node;
    row.l.item.container = svc::ItemContainer::Backpack;
    row.l.item.item_record_id = record;
    row.l.item.instance_guid = fresh();
    row.l.item.quantity = quantity;
    row.l.item.quality = quality;
    row.l.item.durability = 11;
    row.l.item.created_at_ms = 1'771'299'474'000ll;
    row.l.price_per_unit = price;
    row.l.status = 0;
    row.l.issue_date_ms = market_db::wall_ms() - issued_ago_ms;
    row.l.expiry_date_ms = market_db::wall_ms() + expires_in_ms;
    rows.push_back(row);
    names[seller] = seller_name;
    return row.l.id;
}

market_db::Row* MarketDb::find_row(const std::string& id) {
    for (market_db::Row& r : rows) {
        if (r.l.id == id) return &r;
    }
    return nullptr;
}

int32_t MarketDb::status_of(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu);
    const market_db::Row* r = find_row(id);
    return r ? r->status : -1;
}

int32_t MarketDb::quantity_of(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu);
    const market_db::Row* r = find_row(id);
    return r ? r->l.item.quantity : -1;
}

int64_t MarketDb::copper_of(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu);
    for (const svc::WalletEntry& e : purses[id]) {
        if (e.currency_guid == items::kCopperCurrency) return e.amount;
    }
    return 0;
}

int64_t MarketDb::collected_of(int64_t node) {
    std::lock_guard<std::mutex> lock(mu);
    return collected[node];
}

int64_t MarketDb::units_of(const std::string& id, int64_t record) {
    std::lock_guard<std::mutex> lock(mu);
    int64_t n = 0;
    for (const svc::InventoryItem& it : bags[id]) {
        if (it.item_record_id == record) n += it.quantity;
    }
    return n;
}

std::vector<svc::Mail> MarketDb::sale_mails(const std::string& owner) {
    std::lock_guard<std::mutex> lock(mu);
    std::vector<svc::Mail> out;
    for (const market_db::MailRow& m : mails) {
        if (m.owner == owner && m.mail.money > 0) out.push_back(m.mail);
    }
    return out;
}

std::vector<svc::Mail> MarketDb::mails_of(const std::string& owner) {
    std::lock_guard<std::mutex> lock(mu);
    std::vector<svc::Mail> out;
    for (const market_db::MailRow& m : mails) {
        if (m.owner == owner) out.push_back(m.mail);
    }
    return out;
}

svc::Character MarketDb::stored_character(svc::Character base) {
    std::lock_guard<std::mutex> lock(mu);
    if (bags.count(base.id) != 0) base.items = bags[base.id];
    if (purses.count(base.id) != 0) base.wallet = purses[base.id];
    if (kept_buffs.count(base.id) != 0) base.effects = kept_buffs[base.id];
    return base;
}

void MarketDb::store_character(const svc::Character& c) {
    std::lock_guard<std::mutex> lock(mu);
    bags[c.id] = c.items;
    purses[c.id] = c.wallet;
    kept_buffs[c.id] = c.effects;
}

std::vector<svc::SavedEffect> MarketDb::buffs_of(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu);
    return kept_buffs[id];
}

bool MarketDb::wait_started(int milliseconds) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(milliseconds), [this] { return started; });
}

void MarketDb::release_all() {
    std::lock_guard<std::mutex> lock(mu);
    hold_buy = hold_remove = hold_expire = hold_claim = hold_storefront = false;
    cv.notify_all();
}

void MarketDb::reset_started() {
    std::lock_guard<std::mutex> lock(mu);
    started = false;
}

svc::MarketListingsResult MarketDb::list_market_listings() {
    std::lock_guard<std::mutex> lock(mu);
    svc::MarketListingsResult r;
    r.status = svc::CallStatus::Ok;
    for (const market_db::Row& row : rows) {
        if (row.status != market_db::kListed) continue;
        svc::MarketListing l = row.l;
        l.seller_name = names[l.seller_id];
        r.listings.push_back(l);
    }
    for (const auto& [node, rate] : rates) r.node_taxes.push_back({node, rate, collected[node]});
    for (const auto& [key, text] : storefronts) r.storefronts.push_back({key.first, key.second, text});
    for (const auto& [node, raises] : header_raises) {
        if (raises > 0) r.node_headers.push_back({node, raises});
    }
    return r;
}

std::string MarketDb::storefront_of(int64_t node, const std::string& seller) {
    std::lock_guard<std::mutex> lock(mu);
    const auto it = storefronts.find({node, seller});
    return it == storefronts.end() ? std::string() : it->second;
}

int64_t MarketDb::raises_of(int64_t node) {
    std::lock_guard<std::mutex> lock(mu);
    return header_raises[node];
}

svc::StorefrontResult MarketDb::set_storefront_now(const svc::StorefrontRequest& r) {
    std::unique_lock<std::mutex> lock(mu);
    ++storefront_calls;
    storefront_requests.push_back(r);
    started = true;
    cv.notify_all();
    cv.wait(lock, [this] { return !hold_storefront; });
    svc::StorefrontResult out;
    out.status = svc::CallStatus::Ok;
    if (fail_storefront_before > 0) {
        --fail_storefront_before;
        out.status = svc::CallStatus::Unavailable;
        out.reason = "the service is down";
        return out;
    }
    bool listed = false;
    for (const market_db::Row& row : rows) listed = listed || (row.l.seller_id == r.character_id && row.l.node == r.node && row.status == market_db::kListed);
    const auto key = std::make_pair(r.node, r.character_id);
    const std::string current = storefronts.count(key) != 0 ? storefronts[key] : std::string();
    out.description = current;
    out.header_raises = header_raises[r.node];
    if (!listed) {
        out.outcome = svc::StorefrontOutcome::NoListing;
        return out;
    }
    if (current == r.description) {
        out.outcome = svc::StorefrontOutcome::Unchanged;
    } else {
        if (r.description.empty()) storefronts.erase(key);
        else storefronts[key] = r.description;
        out.description = r.description;
        out.header_raises = ++header_raises[r.node];
        out.outcome = svc::StorefrontOutcome::Done;
    }
    if (lose_storefront_answers > 0) {
        --lose_storefront_answers;
        out = svc::StorefrontResult{};
        out.status = svc::CallStatus::Unavailable;
        out.reason = "the answer was lost";
    }
    return out;
}

svc::MarketSaveResult MarketDb::save_inventory_and_listing_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet,
                                                               std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>,
                                                               const svc::MarketListing& listing) {
    std::lock_guard<std::mutex> lock(mu);
    ++listing_saves;
    if (find_row(listing.id)) return svc::MarketSaveResult{svc::CallStatus::Ok, std::string(), true};
    market_db::Row row;
    row.l = listing;
    row.l.seller_id = id;
    rows.push_back(row);
    bags[id] = std::move(items);
    purses[id] = std::move(wallet);
    return svc::MarketSaveResult{svc::CallStatus::Ok, std::string(), false};
}

void MarketDb::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                              std::vector<int64_t> known, std::vector<svc::WarehouseItem> warehouse) {
    {
        std::lock_guard<std::mutex> lock(mu);
        bags[id] = items;
        purses[id] = wallet;
    }
    RecordingSink::save_inventory(id, std::move(items), std::move(wallet), std::move(jobs), std::move(known));
    (void)warehouse;
}

void MarketDb::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                              std::vector<int64_t> known, std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> effects) {
    {
        std::lock_guard<std::mutex> lock(mu);
        kept_buffs[id] = std::move(effects);
    }
    save_inventory(id, std::move(items), std::move(wallet), std::move(jobs), std::move(known), std::move(warehouse));
}

svc::BuyResult MarketDb::buy_listing_now(const svc::BuyRequest& r) {
    std::unique_lock<std::mutex> lock(mu);
    ++buy_calls;
    buys.push_back(r);
    started = true;
    cv.notify_all();
    cv.wait(lock, [this] { return !hold_buy; });
    svc::BuyResult out;
    out.status = svc::CallStatus::Ok;
    if (fail_buy_before > 0) {
        --fail_buy_before;
        out.status = svc::CallStatus::Unavailable;
        out.reason = "the service is down";
        return out;
    }
    market_db::Row* row = find_row(r.listing_id);
    const auto prev = purchases.find(r.purchase_id);
    if (prev != purchases.end()) {
        out.outcome = svc::MarketOutcome::Replayed;
        out.seller_id = row ? row->l.seller_id : std::string();
        if (lose_all_answers) {
            out = svc::BuyResult{};
            out.status = svc::CallStatus::Unavailable;
            out.reason = "the answer was lost";
        }
        return out;
    }
    const auto refuse = [&](svc::MarketOutcome o, int32_t available = 0) {
        out.outcome = o;
        out.available = available;
        return out;
    };
    if (!row) return refuse(svc::MarketOutcome::ListingGone);
    if (row->l.seller_id == r.character_id) return refuse(svc::MarketOutcome::OwnListing);
    if (row->status != market_db::kListed) return refuse(svc::MarketOutcome::ListingGone);
    if (row->l.expiry_date_ms > 0 && market_db::wall_ms() >= row->l.expiry_date_ms) return refuse(svc::MarketOutcome::ListingExpired);
    if (row->l.price_per_unit != r.price_per_unit) return refuse(svc::MarketOutcome::PriceChanged, row->l.item.quantity);
    if (r.quantity > row->l.item.quantity) return refuse(svc::MarketOutcome::Quantity, row->l.item.quantity);
    const float stored = rates.count(row->l.node) != 0 ? rates[row->l.node] : 0.5f;
    if (stored != r.tax_rate) return refuse(svc::MarketOutcome::RateChanged, row->l.item.quantity);
    bags[r.character_id] = r.bags.items;
    purses[r.character_id] = r.bags.wallet;
    const int64_t sum = row->l.price_per_unit * r.quantity;
    const std::string seller = row->l.seller_id;
    if (r.quantity == row->l.item.quantity) row->status = market_db::kSold;
    else row->l.item.quantity -= r.quantity;
    market_db::MailRow* sale = nullptr;
    for (market_db::MailRow& m : mails) {
        if (m.listing == row->l.id && !m.mail.money_claimed && (m.mail.status & svc::kMailStatusDeleted) == 0) sale = &m;
    }
    if (sale) {
        sale->mail.money += sum;
        sale->sold += r.quantity;
        sale->mail.status &= ~svc::kMailStatusRead;
        sale->mail.body = std::to_string(sale->sold) + " x " + r.item_name + " sold";
    } else {
        market_db::MailRow m;
        m.owner = seller;
        m.listing = row->l.id;
        m.sold = r.quantity;
        m.mail.id = fresh();
        m.mail.sender = "Marketplace";
        m.mail.subject = "Item sold";
        m.mail.body = std::to_string(r.quantity) + " x " + r.item_name + " sold";
        m.mail.money = sum;
        m.mail.issued_at_ms = market_db::wall_ms();
        mails.push_back(m);
        sale = &mails.back();
    }
    collected[row->l.node] += r.tax;
    if (rates.count(row->l.node) == 0) rates[row->l.node] = stored;
    purchases[r.purchase_id] = row->l.id;
    out.outcome = svc::MarketOutcome::Done;
    out.seller_id = seller;
    out.seller_mail = sale->mail;
    if (lose_buy_answers > 0 || lose_all_answers) {
        if (lose_buy_answers > 0) --lose_buy_answers;
        out = svc::BuyResult{};
        out.status = svc::CallStatus::Unavailable;
        out.reason = "the answer was lost";
    }
    return out;
}

svc::RemoveResult MarketDb::remove_listing_now(const svc::RemoveRequest& r) {
    std::unique_lock<std::mutex> lock(mu);
    ++remove_calls;
    removes.push_back(r);
    started = true;
    cv.notify_all();
    cv.wait(lock, [this] { return !hold_remove; });
    svc::RemoveResult out;
    out.status = svc::CallStatus::Ok;
    market_db::Row* row = find_row(r.listing_id);
    if (!row || row->l.seller_id != r.character_id) {
        out.outcome = svc::MarketOutcome::ListingGone;
        return out;
    }
    if (row->status == market_db::kRemoved) {
        out.outcome = svc::MarketOutcome::Replayed;
        return out;
    }
    if (row->status != market_db::kListed) {
        out.outcome = svc::MarketOutcome::ListingGone;
        return out;
    }
    if (row->l.expiry_date_ms > 0 && market_db::wall_ms() >= row->l.expiry_date_ms) {
        out.outcome = svc::MarketOutcome::ListingExpired;
        return out;
    }
    if (row->l.item.quantity != r.expected_quantity) {
        out.outcome = svc::MarketOutcome::Quantity;
        out.available = row->l.item.quantity;
        return out;
    }
    bags[r.character_id] = r.bags.items;
    purses[r.character_id] = r.bags.wallet;
    row->status = market_db::kRemoved;
    out.outcome = svc::MarketOutcome::Done;
    if (lose_remove_answers > 0) {
        --lose_remove_answers;
        out = svc::RemoveResult{};
        out.status = svc::CallStatus::Unavailable;
        out.reason = "the answer was lost";
    }
    return out;
}

svc::ExpireResult MarketDb::expire_listing_now(const std::string& id, const std::string& name) {
    std::unique_lock<std::mutex> lock(mu);
    ++expire_calls;
    expired_ids.push_back(id);
    started = true;
    cv.notify_all();
    cv.wait(lock, [this] { return !hold_expire; });
    svc::ExpireResult out;
    out.status = svc::CallStatus::Ok;
    if (fail_expire_before > 0) {
        --fail_expire_before;
        out.status = svc::CallStatus::Unavailable;
        return out;
    }
    market_db::Row* row = find_row(id);
    if (!row) {
        out.outcome = svc::MarketOutcome::ListingGone;
        return out;
    }
    if (row->status == market_db::kExpiredClaimed) {
        out.outcome = svc::MarketOutcome::Replayed;
        out.seller_id = row->l.seller_id;
        return out;
    }
    if (row->status != market_db::kListed) {
        out.outcome = svc::MarketOutcome::ListingGone;
        return out;
    }
    if (!(row->l.expiry_date_ms > 0 && market_db::wall_ms() >= row->l.expiry_date_ms)) {
        out.outcome = svc::MarketOutcome::NotExpired;
        return out;
    }
    row->status = market_db::kExpiredClaimed;
    market_db::MailRow m;
    m.owner = row->l.seller_id;
    m.mail.id = fresh();
    m.mail.sender = "Marketplace";
    m.mail.subject = "Listing expired";
    m.mail.body = "Your listing of " + std::to_string(row->l.item.quantity) + " x " + name + " ended after 3 days. The item is attached.";
    m.mail.issued_at_ms = market_db::wall_ms();
    svc::MailItem item;
    item.item = row->l.item;
    m.mail.items.push_back(item);
    mails.push_back(m);
    out.outcome = svc::MarketOutcome::Done;
    out.seller_id = row->l.seller_id;
    out.seller_mail = m.mail;
    return out;
}

svc::MailsResult MarketDb::load_mails(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu);
    svc::MailsResult r;
    r.status = svc::CallStatus::Ok;
    for (auto it = mails.rbegin(); it != mails.rend(); ++it) {
        if (it->owner == id && (it->mail.status & svc::kMailStatusDeleted) == 0) r.mails.push_back(it->mail);
    }
    return r;
}

svc::MailSaveResult MarketDb::save_mail(const std::string& id, const svc::Mail& mail) {
    std::lock_guard<std::mutex> lock(mu);
    for (market_db::MailRow& m : mails) {
        if (m.owner == id && m.mail.id == mail.id) {
            m.mail.status |= mail.status;
            return svc::MailSaveResult{svc::CallStatus::Ok, std::string()};
        }
    }
    return svc::MailSaveResult{svc::CallStatus::NotFound, "no such mail"};
}

svc::MailClaimResult MarketDb::claim_mail(const std::string& id, const std::vector<svc::MailClaim>& claims, const std::vector<svc::MoneyClaim>& money_mails, std::vector<svc::InventoryItem> items,
                                          std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>) {
    std::unique_lock<std::mutex> lock(mu);
    ++claim_calls;
    started = true;
    cv.notify_all();
    cv.wait(lock, [this] { return !hold_claim; });
    svc::MailClaimResult r;
    r.status = svc::CallStatus::Ok;
    size_t already = 0;
    ++claim_money_asks;
    for (const svc::MoneyClaim& money : money_mails) {
        market_db::MailRow* row = nullptr;
        for (market_db::MailRow& m : mails) {
            if (m.owner == id && m.mail.id == money.mail_id) row = &m;
        }
        if (!row || row->mail.money <= 0) {
            r.status = svc::CallStatus::NotFound;
            return r;
        }
        if (row->mail.money != money.copper) {
            ++claim_changed_refusals;
            r.status = svc::CallStatus::Refused;
            r.claimed_before = true;
            return r;
        }
        if (row->mail.money_claimed) ++already;
    }
    for (const svc::MailClaim& c : claims) {
        market_db::MailRow* row = nullptr;
        for (market_db::MailRow& m : mails) {
            if (m.owner == id && m.mail.id == c.mail_id) row = &m;
        }
        bool found = false;
        if (row) {
            for (svc::MailItem& it : row->mail.items) {
                if (it.item.instance_guid == c.instance_guid) {
                    found = true;
                    if (it.claimed) ++already;
                }
            }
        }
        if (!found) {
            r.status = svc::CallStatus::NotFound;
            return r;
        }
    }
    if (already > 0) {
        if (already == claims.size() + money_mails.size() && bags[id].size() == items.size() && (money_mails.empty() || purses[id] == wallet)) {
            r.replayed = true;
            return r;
        }
        r.status = svc::CallStatus::Refused;
        r.claimed_before = true;
        return r;
    }
    bags[id] = std::move(items);
    purses[id] = std::move(wallet);
    for (const svc::MoneyClaim& money : money_mails) {
        for (market_db::MailRow& m : mails) {
            if (m.owner == id && m.mail.id == money.mail_id) m.mail.money_claimed = true;
        }
    }
    for (const svc::MailClaim& c : claims) {
        for (market_db::MailRow& m : mails) {
            if (m.owner != id || m.mail.id != c.mail_id) continue;
            for (svc::MailItem& it : m.mail.items) {
                if (it.item.instance_guid == c.instance_guid) it.claimed = true;
            }
        }
    }
    r.claimed = static_cast<int32_t>(claims.size() + money_mails.size());
    return r;
}
