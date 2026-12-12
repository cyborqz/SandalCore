// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  dialogue/talk.h
//
//  One player's conversation with one NPC, as the talking window shows it.  Pure logic over the Book: no network, no clock.  The caller (the session)
//  turns the state into the PlayerController's CurrentDialogueInstance and sends what changed.
//
//  The window has these states, and the client names every move by the node it shows and the index of the line in that node's whole list:
//
//    greeting    after the click: the node the NPC's root leads to (an automatic node first takes its first line whose condition holds, and
//                so on to a node with words), its lines whose conditions hold, and nothing of "where we came from" (no CurrentNode: the greeting is
//                not a step).  An NPC that offers a quest starts at the node its offer names while the quest can be taken, else at its root
//    step        after the player chose a line that leads on: PreviousNode is the node the player was in (none from the greeting), PreviousSelectedChoice the line
//                (its node and index), CurrentNode and the shown node the node it led to.  A line that leads to an automatic node passes through it: the automatic node is
//                the previous node and its chosen line the previous choice
//    offer       a step (or a greeting) that arrives at a node that offers a quest: the node is entered like any other and the quest panel is queued on top of it
//                (`sub`).  The player answers the panel (Accept, Decline or Close); an accepted quest goes on to the node the offer names (none: the talk ends), a declined one ends the talk
//    confirm     (quests, slice 2) a step that arrives at a Confirmation node queues the same kind of panel (ESubDialogueType Confirmation) with no quest: Accept goes on to the node
//                the confirmation names, Decline goes back to the node the player chose the line on (modelled: no recording shows a declined confirmation), Close ends the talk
//    hand-in     (quests part 3, slice 2) a step that arrives at a TurnIn node queues the hand-in panel (ESubDialogueType ItemTurnIn) with the node's quest and the objectives it lists that are
//                active.  The player hands the items in (ServerRequestItemDelivery, which the session answers): what the quest took ends the panel and the talk goes on to the node the TurnIn
//                names (none: it ends).  A close ends the talk and nothing is taken.  A TurnIn node none of whose objectives is active shows nothing (the line that leads there changes nothing)
//    cleared     the line ends the conversation, the client closed the window, the player went away or died: every field back to nothing
//
//  Actions (quests, slice 2): what a conversation does to the character's quests is returned in Result::actions, in the order the conversation ran it, for the session to carry
//  out: a line's own actions when it is chosen, the OnExit actions of the node it leaves, and the OnEnter actions of every node it enters (also an automatic node it passes
//  through).  The nodes the talk has been through are kept (State::visited): a Dialogue objective names the node of its NPC's conversation it is met at.
//  Objective progress (CompleteDialogueObjective, IncrementDialogueObjective) is the exception: the conversation keeps it (Result::deferred, then Talk::pending_) and hands it over in
//  Result::actions when the conversation ends, so that a talk quest is marked done after the talk and not when its window opens.
//
//    buy orders  a step (or a greeting) that arrives at a BuyOrderFulfillment node (the Buy Order Manager's, behind Node_IsBuyOrderActive) queues the buy order panel
//                (ESubDialogueType BuyOrderFulfillment) and says so (Result::open_buy_orders): the session opens the window over the conversation and the player closes it with
//                the panel's Close, which ends the talk
//    item offer  (quests from items) the use of an item that offers a quest opens a conversation that no NPC holds (kItemSource): no node and no line, only the quest panel on top.  The player's
//                answer to the panel (Accept, Decline or Close) ends it; the session starts the quest on an Accept (it needs the item, which the talk does not know)
//
//  What this milestone does not do (it opens no windows but a shop's, the warehouse and the buy orders): an action that is not a quest action or a certification action (a window
//  that is not a shop's ...) is skipped and reported; a line that ends the conversation but has such an action changes nothing (the window stays).  ExhaustBehavior is
//  CloseAndClear for all but one node of the data, and every node is treated so.  A certification action of a line is put in Result::certifications for the caller to apply (the
//  conversation changes no profession); the caller's `CertifyAllowed` decides whether the player may take it, and one it refuses leaves the conversation as it was.  A
//  certification action of a node's OnEnter or OnExit list is still skipped (the data has none).   // #19 (MrJambix)
//  A node with no line that shows is shown with its words alone: the talking window adds a close option of its own ("Farewell." for a person, "Close" for anything else) and the
//  player ends the conversation with it, so the last words of most conversations are seen before the talk ends.  A node with neither words nor a line (a placeholder root) shows
//  nothing: a click on an NPC that starts at one does nothing, a line that leads to one ends the conversation, and what entering it does still happens.
// ============================================================================
#pragma once

#include "dialogue/requirement.h"
#include "protocol/repl/dialogue_rpc.h"

#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd::dialogue {

/// The most automatic nodes one step may pass through (the data's longest chain is 6).
inline constexpr int kMaxAutomaticSteps = 8;

enum class Outcome { Changed, Nothing, Refused };

/// A certification action a line asks for: one tier up (Promote) or down (Demote) for a profession.  The conversation changes no profession itself: the caller applies it after
/// the step (`Result::certifications`) and passes `CertifyAllowed` so that a step the player may not take changes nothing.
struct Certification {
    int64_t profession = 0;
    bool    promote = true;
};

/// Whether the player may take a certification action; `why` says why not.  False keeps the conversation as it was (the line changes nothing, as a line whose action is not done).
using CertifyAllowed = std::function<bool(int64_t profession, bool promote, std::string& why)>;

struct Result {
    Outcome                  outcome = Outcome::Nothing;
    std::string              why;       // for the log: why nothing changed, or what was skipped
    std::vector<std::string> skipped;   // actions of a line or node that were not done ("GiveItems")
    int64_t                  open_vendor = 0;   // the line opens this shop (a VendorDef): the caller opens its window; the conversation itself is left as it is
    /// The certification actions the step took, in the order the line lists them (SetCertificationLevel with a profession): the caller moves each profession one tier.
    std::vector<Certification> certifications;
    bool                     offer = false;     // the conversation now shows a quest offer (state().sub)
    bool                     offer_answered = false;   // the quest offer was answered or refused: the update carries the cleared queue and ExhaustBehavior
    int                      open_warehouse = 0;   // storage, step 0: the line opens the character's warehouse (the action response OpenPlayerWarehouse): its StorageAccessConfig; the conversation ends
    // Node citizenship: contributed by MrJambix in #19.
    /// Node citizenship: the line's action response AddNodeCitizenship (1: the join dialog opens), RemoveNodeCitizenship (2: the renounce warning opens) or AddNodeMayorCandidate
    /// (3: the character stands for mayor); the conversation goes on.
    int                      citizenship = 0;
    int64_t                  citizenship_vendor = 0;   // AddNodeCitizenship's shop of the tax receipts (0: none)
    /// Buy orders: the talk reached a BuyOrderFulfillment node (the Buy Order Manager's), whose panel (ESubDialogueType BuyOrderFulfillment) is queued on top: the caller opens the
    /// window with the NPC's node (session/player_buy_orders.cpp).
    bool                     open_buy_orders = false;
    /// Nodes 3: the talk ran the Construction Foreman's action response Construction_Constribution_AR (EActionResponse::OpenBuildingContributionWindow): the caller opens the
    /// node's building contribution window (session/player_node_buildings.cpp).  content.db names no kind for it (contentc keeps the kinds worldd answered before), so the
    /// lines are known by their nodes: kContributionWindowNodes.
    bool                     open_contribution = false;
    /// Quests, slice 2: the quest actions the conversation ran, in order, for the session to carry out (`node` is the node whose line or enter / exit list holds each).  Objective
    /// progress (CompleteDialogueObjective, IncrementDialogueObjective) is among them only in the result of the step that ends the conversation.
    struct Run {
        int64_t                      node = 0;
        content::DialogueActionRow   action;
        std::set<int64_t>            visited;   // objective progress: the nodes the conversation had been through when the action ran
    };
    std::vector<Run>         actions;
    std::vector<Run>         deferred;   // the objective progress this step earned, until the step is kept (the talk holds it from then on)
    bool                     silent = false;   // the click found a placeholder node (no words, no line) whose entering did its quest actions: no window opens, the actions still run
    std::set<int64_t>        visited;   // the nodes the talk has been through, with the ones this step entered (the state may be cleared by the time the caller reads it)
};

class Talk {
public:
    /// One line of the window: the node it belongs to and its index in that node's whole list.
    struct Line {
        int64_t node = 0;
        int32_t index = 0;
        bool operator==(const Line&) const = default;
    };

    /// The panel queued on top of the conversation (SubDialogueInstance: QuestAccept, Confirmation or the hand-in panel).
    struct Sub {
        uint8_t              type = 2;            // ESubDialogueType: 2 QuestAccept, 3 ItemTurnIn, 4 Confirmation, 5 BuyOrderFulfillment   // #19 (MrJambix)
        int64_t              quest = 0;           // the quest on offer or handed in for (0 for a confirmation)
        int64_t              node = 0;            // the node that offers it
        int64_t              previous_node = 0;   // the node the player left to get there
        int64_t              pending_next = 0;    // where the talk goes on after the quest is taken or the items are handed in (0: it ends)
        std::vector<int64_t> objectives;          // the objectives the node names (a hand-in: the ones that are active)
        bool operator==(const Sub&) const = default;
    };

    /// CurrentDialogueInstance as the talking window uses it.
    struct State {
        uint64_t          source = 0;                 // the NPC (its actor id); 0: no conversation
        int64_t           previous_node = 0;
        int64_t           previous_choice_node = 0;
        int32_t           previous_choice_index = 0;
        int64_t           current_node = 0;           // 0 in the greeting
        int64_t           shown_node = 0;             // the node whose words are shown
        bool              greeting = false;
        std::vector<Line> lines;                      // the lines shown
        std::optional<Sub> sub;                       // the quest offer on top, if any
        std::set<int64_t> visited;                    // quests, slice 2: every node the talk has been through (the shown node, the automatic ones it passed)
        bool operator==(const State&) const = default;
    };

    bool         open() const { return state_.source != 0; }
    const State& state() const { return state_; }

    /// Quests from items: the source of a conversation that no NPC holds (an item's quest offer).  No actor has this id, so a lookup of the source in the registry finds nobody.
    static constexpr uint64_t kItemSource = ~uint64_t{0};

    /// Whether the open conversation is an item's quest offer (begin_item_offer) and not an NPC's talk.
    bool item_offer() const { return state_.source == kItemSource; }

    /// The use of an item that offers a quest (quests from items): a conversation with no NPC and no node, whose one content is the quest panel on top (QuestAccept, the quest on offer).
    /// The player answers it with the panel's Accept, Decline or Close, as for a quest an NPC offers; finish_sub() and close() end it.  Refused (nothing changes) when a conversation
    /// is open already or `quest` is 0.
    Result begin_item_offer(int64_t quest) {
        Result r;
        r.outcome = Outcome::Refused;
        if (open()) { r.why = "a conversation is open already"; return r; }
        if (quest == 0) { r.why = "no quest to offer"; return r; }
        pending_.clear();
        State s;
        s.source = kItemSource;
        Sub sub;   // type 2 (QuestAccept); no offering node, no node to go on at: an answer ends the conversation
        sub.quest = quest;
        s.sub = std::move(sub);
        state_ = std::move(s);
        r.offer = true;
        r.outcome = Outcome::Changed;
        return r;
    }

    /// The click on an NPC whose root is `root`: opens the conversation with its greeting, at `offered_node` (the node an offered quest names) when that is not 0, else at the root's
    /// top node.  Refused (nothing changes) when one is open, there is no conversation, it leads nowhere (an automatic node with no line that holds) or starts at a node this
    /// milestone cannot show.
    Result begin(const Book& book, Evaluator& ev, uint64_t source, int64_t root, int64_t offered_node = 0) {
        Result r;
        r.outcome = Outcome::Refused;
        if (open()) { r.why = "a conversation is open already"; return r; }
        pending_.clear();
        const int64_t top = offered_node != 0 ? offered_node : book.top_node(root);
        if (top == 0) { r.why = book.has_root(root) ? "the root has no conversation" : "the root is not in the data"; return r; }
        std::vector<Pass> passes;
        std::string why;
        const auto shown = resolve(book, ev, top, passes, why);
        if (!shown) { r.why = why; return r; }
        const content::DialogueNodeRow* n = book.node(*shown);
        State s;
        s.source = source;
        s.shown_node = *shown;
        s.greeting = true;
        s.lines = visible(book, ev, *shown);
        if (n->type == "Response" && s.lines.empty() && !n->has_text) {   // nothing to show, not even words: entering the node still does what it does
            entering(book, passes, *shown, s, r);
            commit(r);
            finish(r);   // (no window carries this talk: what it earned is carried out at once)
            r.why = "the node " + std::to_string(*shown) + " has no words and no line that shows";
            if (!r.actions.empty()) {
                r.outcome = Outcome::Nothing;
                r.silent = true;
                r.why += "; entering it ran its quest actions";
            }
            return r;
        }
        if (!enter(book, ev, *n, *shown, 0, s, r)) return r;
        entering(book, passes, *shown, s, r);
        state_ = std::move(s);
        commit(r);
        r.outcome = Outcome::Changed;
        return r;
    }

    /// The player chose a line (ResponseType Choice).  Refused, changing nothing, for a conversation that is not open, a node other than the one shown or a line that
    /// is not shown.  Otherwise the line's actions are skipped (and listed); it leads to the next node, ends the conversation (no actions) or changes nothing.
    /// A certification action is asked of `certify` (when given): refused there, the line changes nothing and the conversation stays as it is.
    Result choose(const Book& book, Evaluator& ev, const protocol::repl::DialogueResponse& response, const CertifyAllowed& certify = {}) {
        Result r;
        r.outcome = Outcome::Refused;
        if (!open()) { r.why = "no conversation is open"; return r; }
        if (response.response_type != static_cast<uint8_t>(protocol::repl::DialogueResponseType::Choice)) { r.why = "not a choice"; return r; }
        if (state_.sub) { r.why = "a quest offer is open: the player answers it first"; return r; }
        if (response.node != state_.shown_node) {
            r.why = "the choice names node " + std::to_string(response.node) + ", the window shows " + std::to_string(state_.shown_node);
            return r;
        }
        bool shown = false;
        for (const Line& l : state_.lines) shown = shown || l.index == response.choice_index;
        if (!shown) { r.why = "line " + std::to_string(response.choice_index) + " is not among the lines shown"; return r; }
        const content::DialogueNodeRow* from = book.node(state_.shown_node);
        if (!from || response.choice_index < 0 || static_cast<size_t>(response.choice_index) >= from->choices.size()) { r.why = "the node has no such line"; return r; }
        const content::DialogueChoiceRow& line = from->choices[static_cast<size_t>(response.choice_index)];
        size_t others = 0;   // the actions that are not a shop's window and not a quest action
        for (const auto& a : line.actions) {
            if (a.action == "OpenWindow" && a.window == "Vendor" && a.vendor != 0) {
                if (r.open_vendor == 0) r.open_vendor = a.vendor;
                continue;
            }
            if (a.action == "ActionResponse" && a.response == "OpenPlayerWarehouse") {
                if (r.open_warehouse == 0) r.open_warehouse = a.access_config > 0 && a.access_config < 64 ? static_cast<int>(a.access_config) : 7;
                continue;
            }
            // Node citizenship: contributed by MrJambix in #19.
            if (a.action == "ActionResponse" && (a.response == "AddNodeCitizenship" || a.response == "RemoveNodeCitizenship" || a.response == "AddNodeMayorCandidate")) {
                if (r.citizenship == 0) {
                    r.citizenship = a.response == "AddNodeCitizenship" ? 1 : a.response == "RemoveNodeCitizenship" ? 2 : 3;
                    r.citizenship_vendor = a.vendor;
                }
                continue;
            }
            if (contribution_line(from->guid, a)) {
                r.open_contribution = true;
                continue;
            }
            if (is_quest_action(a)) {
                note(r, from->guid, a, state_.visited);
                continue;
            }
            if (a.action == "SetCertificationLevel" && a.profession != 0 && (a.certification == 1 || a.certification == 2)) {
                // a certification action: the player may take it now (the caller checks the level, the cap and the tier's limit); the caller moves the profession after the step
                if (certify) {
                    std::string why;
                    if (!certify(a.profession, a.certification == 1, why)) {
                        drop(r);
                        r.outcome = Outcome::Nothing;
                        r.why = why;
                        return r;
                    }
                }
                r.certifications.push_back({a.profession, a.certification == 1});
                continue;
            }
            ++others;
            r.skipped.push_back(a.window.empty() ? a.action : a.action + "/" + a.window);
        }
        leaving(*from, r, state_.visited);
        r.visited = state_.visited;
        if (line.next == 0) {
            // a line that ends the conversation and opens a shop leaves the conversation as it is: the client closes its own window as the shop's opens
            if (r.open_vendor != 0) { drop(r); r.outcome = Outcome::Nothing; r.why = "the line opens a shop"; return r; }
            // a line that opens the warehouse ends the conversation (the talking window clears) and the window opens in its place
            if (!line.actions.empty() && others > 0) { drop(r); r.outcome = Outcome::Nothing; r.why = "the line's actions are not done yet"; return r; }
            commit(r);
            finish(r);   // the conversation is over: the objective progress it earned is carried out now
            state_ = State{};
            r.outcome = Outcome::Changed;
            return r;
        }
        std::vector<Pass> passes;
        std::string why;
        const auto target = resolve(book, ev, line.next, passes, why);
        if (!target) { drop(r); r.outcome = Outcome::Nothing; r.why = why; return r; }
        const content::DialogueNodeRow* n = book.node(*target);
        State s = state_;
        s.previous_node = state_.current_node;
        s.previous_choice_node = from->guid;
        s.previous_choice_index = response.choice_index;
        s.current_node = line.next;
        for (const Pass& p : passes) {   // an automatic node passed through is the node the player came from, its chosen line the line chosen last
            const content::DialogueNodeRow* a = book.node(p.node);
            s.previous_node = p.node;
            s.previous_choice_node = p.node;
            s.previous_choice_index = p.index;
            s.current_node = a->choices[static_cast<size_t>(p.index)].next;
        }
        s.shown_node = *target;
        s.greeting = false;
        s.lines = visible(book, ev, *target);
        s.sub.reset();
        Result entered;
        if (n->type == "Response" && s.lines.empty() && !n->has_text) {   // nothing to say, not even words: the talk ends here (what entering the node does still happens)
            entering(book, passes, *target, s, r);
            commit(r);
            finish(r);
            state_ = State{};
            r.outcome = Outcome::Changed;
            r.why = "the node " + std::to_string(*target) + " has no words and no line that shows";
            return r;
        }
        if (!enter(book, ev, *n, *target, state_.shown_node, s, entered)) { drop(r); r.outcome = Outcome::Nothing; r.why = entered.why; return r; }
        r.offer = entered.offer;
        r.open_buy_orders = entered.open_buy_orders;   // #19 (MrJambix)
        entering(book, passes, *target, s, r);
        state_ = std::move(s);
        commit(r);
        r.outcome = Outcome::Changed;
        return r;
    }

    /// The quest offer on top, if any.
    const std::optional<Sub>& sub() const { return state_.sub; }

    /// The player answered the quest panel and the caller has done what the answer asks (taken the quest, or not).  The queue is cleared; a quest that was taken goes on to the node the
    /// offer names when there is one that shows, else the talk ends, as it does for a quest that was declined or refused.  Nothing when no offer is open.
    Result finish_sub(const Book& book, Evaluator& ev, bool taken, bool back = false) {
        Result r;
        if (!open() || !state_.sub) return r;
        const Sub sub = *state_.sub;
        r.outcome = Outcome::Changed;
        r.offer_answered = true;
        r.visited = state_.visited;
        if (!taken && back && sub.type == 4 && sub.previous_node != 0) {   // a declined confirmation: back to the node the player chose the line on
            State s = state_;
            s.sub.reset();
            s.previous_node = sub.node;
            s.previous_choice_node = sub.node;
            s.previous_choice_index = 0;
            s.current_node = sub.previous_node;
            s.shown_node = sub.previous_node;
            s.greeting = false;
            s.lines = visible(book, ev, sub.previous_node);
            if (!s.lines.empty()) {
                state_ = std::move(s);
                return r;
            }
        }
        if (taken && sub.pending_next != 0) {
            std::vector<Pass> passes;
            std::string why;
            if (const auto next = resolve(book, ev, sub.pending_next, passes, why)) {
                const content::DialogueNodeRow* n = book.node(*next);
                State s = state_;
                s.sub.reset();
                s.previous_node = sub.node;
                s.previous_choice_node = sub.node;
                s.previous_choice_index = 0;
                s.current_node = sub.pending_next;
                for (const Pass& p : passes) {
                    s.previous_node = p.node;
                    s.previous_choice_node = p.node;
                    s.previous_choice_index = p.index;
                    s.current_node = book.node(p.node)->choices[static_cast<size_t>(p.index)].next;
                }
                s.shown_node = *next;
                s.greeting = false;
                s.lines = visible(book, ev, *next);
                Result entered;
                if (n->type == "Response" && s.lines.empty() && !n->has_text) {   // nothing to say, not even words: the talk ends, what entering the node does still happens
                    entering(book, passes, *next, s, r);
                    commit(r);
                } else if (n->type == "Response" && enter(book, ev, *n, *next, sub.node, s, entered) && !entered.offer) {
                    entering(book, passes, *next, s, r);
                    state_ = std::move(s);
                    commit(r);
                    return r;
                }
            }
        }
        finish(r);   // the conversation is over: the objective progress it earned is carried out now
        state_ = State{};
        return r;
    }

    /// The window closed (the client's Close, a walk away, death, the NPC gone): every field back to nothing.  Nothing when it was not open.  With the book, the node that was shown is
    /// left (its OnExit actions are in Result::actions).
    Result close(const Book* book = nullptr) {
        Result r;
        if (!open()) return r;
        r.offer_answered = state_.sub.has_value();
        r.visited = state_.visited;
        if (book && !state_.sub) {
            if (const content::DialogueNodeRow* n = book->node(state_.shown_node)) leaving(*n, r, state_.visited);
        }
        commit(r);
        finish(r);   // the conversation is over: the objective progress it earned is carried out now
        state_ = State{};
        r.outcome = Outcome::Changed;
        return r;
    }

private:
    struct Pass {
        int64_t node = 0;    // an automatic node passed through
        int32_t index = 0;   // the line it took
    };

    /// Whether the node can be shown, and what it adds to the state: an AcceptQuest node queues the quest panel, a Confirmation node the confirmation, a Response node is shown with the lines
    /// that show (none: its words alone, and the window's own close option).  `from` is the node the player left.
    static bool enter(const Book& book, Evaluator& ev, const content::DialogueNodeRow& n, int64_t guid, int64_t from, State& s, Result& r) {
        if (n.type == "AcceptQuest") {
            const content::QuestAcceptRow* offer = book.accept(guid);
            if (!offer || offer->quest == 0) { r.outcome = Outcome::Refused; r.why = "the offer node " + std::to_string(guid) + " is not in the data"; return false; }
            Sub sub;
            sub.quest = offer->quest;
            sub.node = guid;
            sub.previous_node = from;
            sub.pending_next = offer->on_success;
            sub.objectives = offer->objectives;
            s.sub = std::move(sub);
            r.offer = true;
            return true;
        }
        if (n.type == "Confirmation") {
            const std::optional<int64_t> confirm = book.confirm(guid);
            if (!confirm) { r.outcome = Outcome::Refused; r.why = "the confirmation node " + std::to_string(guid) + " is not in the data"; return false; }
            Sub sub;
            sub.type = 4;
            sub.node = guid;
            sub.previous_node = from;
            sub.pending_next = *confirm;
            s.sub = std::move(sub);
            r.offer = true;
            return true;
        }
        if (n.type == "TurnIn") {   // quests part 3, slice 2: the hand-in panel, listing the objectives of the node's quest that the character has active
            const content::QuestAcceptRow* turn = book.turn_in(guid);
            if (!turn || turn->quest == 0) { r.outcome = Outcome::Refused; r.why = "the hand-in node " + std::to_string(guid) + " is not in the data"; return false; }
            Sub sub;
            sub.type = 3;
            sub.quest = turn->quest;
            sub.node = guid;
            sub.previous_node = from;
            sub.pending_next = turn->on_success;
            for (const int64_t o : turn->objectives) {
                if (ev.objective_active(turn->quest, o)) sub.objectives.push_back(o);
            }
            if (sub.objectives.empty()) { r.outcome = Outcome::Refused; r.why = "nothing to hand in at node " + std::to_string(guid) + ": no objective it lists is active"; return false; }
            s.sub = std::move(sub);
            r.offer = true;
            return true;
        }
        // Node stores and buy orders: contributed by MrJambix in #19.
        if (n.type == "BuyOrderFulfillment") {   // buy orders: the Buy Order Manager's window, as a panel over the conversation (UDialogueWidget::HandleBuyOrderFulfillmentSubDialogue)
            Sub sub;
            sub.type = 5;
            sub.node = guid;
            sub.previous_node = from;
            s.sub = std::move(sub);
            r.open_buy_orders = true;
            return true;
        }
        if (n.type != "Response") { r.outcome = Outcome::Refused; r.why = "the node is a " + n.type + " node, which this milestone cannot show"; return false; }
        return true;
    }

    /// Follows automatic nodes from `guid` (each takes its first line whose condition holds) to a node with words.
    static std::optional<int64_t> resolve(const Book& book, Evaluator& ev, int64_t guid, std::vector<Pass>& passes, std::string& why) {
        for (int hops = 0;; ++hops) {
            const content::DialogueNodeRow* n = book.node(guid);
            if (!n) { why = "node " + std::to_string(guid) + " is not in the data"; return std::nullopt; }
            if (n->type != "Automatic") return guid;
            if (hops >= kMaxAutomaticSteps) { why = "more than " + std::to_string(kMaxAutomaticSteps) + " automatic nodes in a row"; return std::nullopt; }
            int taken = -1;
            for (size_t i = 0; i < n->choices.size() && taken < 0; ++i) {
                if (ev.holds(n->choices[i].requirement)) taken = static_cast<int>(i);
            }
            if (taken < 0) { why = "automatic node " + std::to_string(guid) + " has no line that holds"; return std::nullopt; }
            passes.push_back({guid, taken});
            guid = n->choices[static_cast<size_t>(taken)].next;
            if (guid == 0) { why = "an automatic line ends the conversation"; return std::nullopt; }
        }
    }

    /// The lines of a node whose conditions hold.
    static std::vector<Line> visible(const Book& book, Evaluator& ev, int64_t guid) {
        std::vector<Line> out;
        const content::DialogueNodeRow* n = book.node(guid);
        if (!n) return out;
        for (size_t i = 0; i < n->choices.size(); ++i) {
            if (ev.holds(n->choices[i].requirement)) out.push_back({guid, static_cast<int32_t>(i)});
        }
        return out;
    }

    // Service buildings: contributed by MrJambix in #19.
    /// The Construction Foreman's nodes whose lines run Construction_Constribution_AR (OpenBuildingContributionWindow): zLegacy_DD_ServiceNPC_ConstructionForeman_1 (line 3, an
    /// automatic one), _5 and _7 (line 0).  The record scan of the 12 November content.db: no other node names that response.
    static constexpr int64_t kContributionWindowNodes[] = {6064634349883575755ll, 6064634349883575758ll, 6064634349883575761ll};
    static bool contribution_line(int64_t node, const content::DialogueActionRow& a) {
        if (a.action != "ActionResponse" || !a.response.empty()) return false;
        for (const int64_t n : kContributionWindowNodes) {
            if (n == node) return true;
        }
        return false;
    }

    /// A quest action: what the session carries out for the character's quests (the others are skipped and listed).
    static bool is_quest_action(const content::DialogueActionRow& a) {
        return a.action == "CompleteDialogueObjective" || a.action == "IncrementDialogueObjective" || a.action == "ActivateObjective" || a.action == "RevealObjective" ||
               a.action == "FailObjective" || a.action == "GiveItems";
    }

    /// A quest action the conversation ran: carried out with the step (`actions`), except objective progress, which waits for the end of the conversation (`deferred`, with the nodes
    /// visited so far: the objective it counts for names one of them).
    static void note(Result& r, int64_t node, const content::DialogueActionRow& a, const std::set<int64_t>& visited) {
        if (a.action == "CompleteDialogueObjective" || a.action == "IncrementDialogueObjective") r.deferred.push_back({node, a, visited});
        else r.actions.push_back({node, a, {}});
    }

    static void collect(int64_t node, const std::vector<content::DialogueActionRow>& list, const char* what, Result& r, const std::set<int64_t>& visited) {
        for (const auto& a : list) {
            if (is_quest_action(a)) note(r, node, a, visited);
            else r.skipped.push_back(std::string(what) + ":" + (a.window.empty() ? a.action : a.action + "/" + a.window));
        }
    }

    /// The talk enters `node` (after the automatic nodes in `passes`): their OnEnter actions run, and the nodes are visited.
    static void entering(const Book& book, const std::vector<Pass>& passes, int64_t node, State& s, Result& r) {
        for (const Pass& p : passes) {
            s.visited.insert(p.node);
            // Service buildings: contributed by MrJambix in #19.
            if (const content::DialogueNodeRow* a = book.node(p.node)) {
                collect(p.node, a->on_enter, "OnEnter", r, s.visited);
                // the line an automatic node took: the Construction Foreman's greeting takes the line that opens the contribution window
                if (p.index >= 0 && static_cast<size_t>(p.index) < a->choices.size()) {
                    for (const auto& act : a->choices[static_cast<size_t>(p.index)].actions) r.open_contribution = r.open_contribution || contribution_line(p.node, act);
                }
            }
        }
        s.visited.insert(node);
        if (const content::DialogueNodeRow* n = book.node(node)) collect(node, n->on_enter, "OnEnter", r, s.visited);
        r.visited = s.visited;
    }

    /// The talk leaves `n`: its OnExit actions run.
    static void leaving(const content::DialogueNodeRow& n, Result& r, const std::set<int64_t>& visited) { collect(n.guid, n.on_exit, "OnExit", r, visited); }

    /// The step is kept: the talk holds the objective progress it earned until the conversation ends.
    void commit(Result& r) {
        pending_.insert(pending_.end(), std::make_move_iterator(r.deferred.begin()), std::make_move_iterator(r.deferred.end()));
        r.deferred.clear();
    }
    /// The conversation ends: everything the talk held is handed over, after what the step itself did.
    void finish(Result& r) {
        r.actions.insert(r.actions.end(), std::make_move_iterator(pending_.begin()), std::make_move_iterator(pending_.end()));
        pending_.clear();
    }
    /// The step changes nothing: what it collected is not done.
    static void drop(Result& r) {
        r.actions.clear();
        r.deferred.clear();
        r.certifications.clear();
    }

    State                    state_;
    std::vector<Result::Run> pending_;   // the objective progress of the conversation so far (see Result::deferred): carried out when it ends
};

}  // namespace aoc::worldd::dialogue
