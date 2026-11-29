// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/mail.inc: the mail cache, the jobs in flight and the admin mail entry (session/player_mail.inc)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
// ============================================================================
public:
    /// Mail: the live mails as the session last read them (the store's order) and the unread count.
    const std::vector<svc::Mail>& mails() const { return mails_; }
    int32_t unread_mail_count() const { return mail_unread_; }
    bool    mail_loaded() const { return mail_loaded_; }
    /// Mail: the worker jobs this session still waits for (a test runs ticks until it is 0).
    size_t  mail_pending() const { return mail_pending_.size(); }
    /// Mail: whether a claim of this character is in flight: no bag save is made until its answer (hand_over_inventory waits), and the claims that come meanwhile wait behind it.
    bool    mail_claim_pending() const { return !mail_claim_in_flight_.empty(); }
    /// Mail: how many claim requests wait behind the one in flight.
    size_t  mail_claims_waiting() const { return mail_claims_waiting_.size(); }

    /// Mail: what the admin mail entry answers: the store's refusal, or the new mail's id and the character's unread count.
    /// A pending answer carries its ticket; take_gm_mail returns it when the create job lands.
    struct GmMailResult {
        bool        ok = false;
        std::string refusal;
        std::string mail_id;
        int32_t     unread = 0;
        bool        pending = false;
        uint64_t    ticket = 0;
    };
    using GmMailDone = std::function<void(uint64_t, const GmMailResult&)>;
    /// Mail: one mail to the character from the admin entry: the texts, and an item record with a count split into stacks (0: no item).
    /// The create runs on the world's worker; the answer is the returned pending ticket (take_gm_mail), or `when_done` when the job lands.
    GmMailResult gm_send_mail(Connection& conn, const std::string& sender, const std::string& subject, const std::string& body,
                              int64_t item_record, int32_t item_count, const std::string& by, GmMailDone when_done = {});
    /// Mail: the admin entry's answer when its create job landed; false while it has not.
    bool take_gm_mail(uint64_t ticket, GmMailResult& out);

    /// Mail: the sink the session reads and writes mails through; a test takes it away to reach a claim's no-sink guard.
    void set_mail_sink(PositionSink* sink) { sink_ = sink; }
    /// A test: a mail in the session's cache (what the store's read would have put there), and the claim of one of its attachments as the mail window's claim makes it.
    void add_mail_for_test(svc::Mail mail) { mails_.push_back(std::move(mail)); }
    bool claim_mail_item_for_test(Connection& conn, size_t mail_index, int32_t item_index) { return mail_claim_one(conn, mail_index, item_index); }

private:
    /// What a request that needed the list does when the load lands.
    enum class MailWaitKind : uint8_t { None, Fetch, Refresh, Detail, Claim, ClaimAll, Status, BulkStatus, ClaimMoney };
    struct MailWait {
        MailWaitKind               kind = MailWaitKind::None;
        std::string                id;        // Detail, Claim, Status
        int32_t                    item = 0;   // Claim
        int32_t                    status = 0; // Status/BulkStatus
        std::vector<std::string>   ids;        // ClaimAll/BulkStatus
    };
    /// One attachment this request placed (a placement may carry several events: a top-up and a split).
    struct MailPlaced {
        std::string    guid;
        bool           moved = false;
        items::Outcome added;
    };
    /// A job the worker has and the session has not applied yet.
    struct PendingMail {
        uint64_t                   ticket = 0;
        MailJobKind                kind = MailJobKind::Load;
        std::vector<MailWait>      waits;      // Load: the requests that waited for it
        std::string                id;
        std::string                guid;       // Claim: the attachment's instance guid
        int32_t                    item = 0;
        std::vector<std::string>   ids;        // Claim/ClaimAll/BulkStatus
        std::vector<std::vector<size_t>> items; // Claim/ClaimAll: the item indices of each id
        std::vector<svc::Mail>     mails;      // Claim/ClaimAll: each mail as it is once its claim is stored; BulkStatus/SaveMail: the copies the worker writes
        std::vector<MailPlaced>    placed;     // Claim/ClaimAll: what the tick changed in the bags
        std::vector<svc::MoneyClaim> money_claims;  // Claim/ClaimAll: the mails whose money the claim takes into the purse (Marketplace sales), each with the copper the purse was credited for it
        int64_t                    money_total = 0;   // ... the copper of them together, which the purse holds already (money_given) until the claim is refused
        bool                       money_given = false;
        bool                       money_only = false;   // the claim of one mail's money alone (ServerClaimMailCurrency)
        GmMailDone                 gm_done;    // CreateMail: the admin entry's answer
    };

    void init_mail(const svc::Character& character);
    bool mail_refresh(const char* why);
    bool mail_start_load(const char* why, Clock::time_point now);
    bool mail_start_load(const char* why, MailWait wait, Clock::time_point now);
    bool mail_wait_for_load(MailWait wait, Clock::time_point now, const char* why);
    int  mail_find(const std::string& id) const;
    bool mail_place(const svc::InventoryItem& item, items::Outcome& added, std::string& why);
    void mail_roll_back(const items::Outcome& added);
    void mail_resync_bags(Connection& conn);
    bool mail_claim_place(PendingMail& job, const svc::MailItem& attachment, Connection& conn);
    void mail_claim_undo_placed(PendingMail& job);
    bool mail_claim_submit(PendingMail job, const std::vector<svc::Mail>& claimed_mails);
    bool mail_claim_apply_state(PendingMail& job, const svc::MailClaimResult& claim);
    void mail_claim_settled(Connection& conn);
    bool mail_defers_hand_over(const char* why, bool periodic);
    bool mail_settle_on_finish();
    bool mail_claims_held() const;
    void mail_send_headers(Connection& conn);
    void mail_send_unread(Connection& conn, const char* why);
    void mail_send_events(Connection& conn, std::vector<bootstrap::ItemEvent> events);
    void mail_send_added(Connection& conn, const std::vector<std::string>& guids);
    void mail_say_bags_full(Connection& conn);
    void mail_send_detail(Connection& conn, const std::string& id);
    void mail_send_status_answers(Connection& conn, const std::vector<std::pair<std::string, int32_t>>& answers);
    bool mail_claim_one(Connection& conn, size_t mail_index, int32_t item_index);
    bool mail_claim_money(Connection& conn, size_t mail_index);
    void mail_say_purse_full(Connection& conn);
    bool mail_claim_all(Connection& conn, const std::vector<std::string>& ids);
    bool mail_bulk_status(Connection& conn, const std::vector<std::string>& ids, int32_t status);
    void mail_update_status(Connection& conn, const std::string& id, int32_t bits);

    void run_mail(Connection& conn, Clock::time_point now);
    void mail_apply(Connection& conn, Clock::time_point now, PendingMail job, MailJobAnswer answer);
    void mail_load_landed(Connection& conn, PendingMail job, const svc::MailsResult& loaded);
    void mail_claim_landed(Connection& conn, PendingMail job, const MailJobAnswer& answer);
    void mail_status_landed(Connection& conn, PendingMail job, const MailJobAnswer& answer);
    void mail_bulk_landed(Connection& conn, PendingMail job, const MailJobAnswer& answer);
    void mail_create_landed(Connection& conn, PendingMail job, const svc::MailResult& made);
    void mail_run_wait(Connection& conn, const MailWait& wait);
    void close_mail(const char* why);

    void on_fetch_mail(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_fetch_mail_num(Connection& conn, const protocol::repl::ClientRpc& rpc);
    void on_get_mail_data(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_refresh_mail_headers(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_claim_mail_item(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_claim_mail_currency(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_claim_all_mail(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_update_mail_status(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_bulk_update_mail_status(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);

    std::vector<svc::Mail> mails_;
    std::map<std::string, std::vector<bootstrap::ItemEvent>> mail_added_events_;   // the placement's events, until the mail save lands
    int32_t                mail_unread_ = 0;
    bool                   mail_loaded_ = false;
    uint64_t               mail_version_ = 0;
    RequestBudget          mail_refresh_budget_{1, std::chrono::seconds(10)};
    RequestBudget          mail_status_budget_{8, std::chrono::seconds(1)};
    size_t                 mail_logged_ = 0;
    size_t                 mail_refused_logged_ = 0;

    std::deque<PendingMail>        mail_pending_;          // the jobs in flight, oldest first
    std::set<std::string>          mail_claim_in_flight_;  // the mails whose claim the worker is writing
    std::deque<MailWait>           mail_claims_waiting_;   // the claim requests that came while one was in flight, in the order they came
    bool                           inventory_save_deferred_ = false;   // a bag hand-over came while a claim was in flight: it is made when the claim is answered
    std::map<uint64_t, GmMailResult> mail_gm_done_;        // the admin sends' answers, for a caller that polls
    uint32_t                       mail_load_failures_ = 0;
    Clock::time_point              mail_load_retry_at_{};  // the first moment a failed load may be tried again
    bool                           mail_load_in_flight_ = false;
