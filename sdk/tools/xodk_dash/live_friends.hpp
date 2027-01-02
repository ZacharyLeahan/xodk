// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The XBOX LIVE tab's profile dialog, opened with A on a profile's row (live_profiles.hpp): the profile's facts and
// DELETE in its left pane, the profile's friends in its right one (<xodk/live/friends.hpp>), each with a status and
// its actions, and ADD FRIEND under them. The friends are those of a sign-in the dialog holds while it is open, so
// the right pane works only for a profile of the active service. A friend in a title reads "PLAYING NAME": Live
// tells the title by its ID, and the name is the console's own (a title in the dash's title folders, else the
// title's saved data). Everything here is the dialog's logic on plain values: where its panes and the questions over
// it stand, what a friend's row says and offers, how a title is named, where a press of the D-pad takes the focus,
// whether the friends pane can be used, what the sign-in does next, and what a failure reads as, so it is tested on
// the PC (tests/xodk_dash_host). main.cpp talks to Live and reads the disk, and screen.cpp draws.

#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/live/live.hpp>
#include "live_profiles.hpp"
#include "live_services.hpp"

namespace dash::live_friends {

// --- Where the dialog stands

struct Box {
    float x;
    float y;
    float width;
    float height;
};

// The edge of a pane to what is in it, the space between the panes, a row action's width and the space between two.
inline constexpr float PANE_PADDING = 8;
inline constexpr float PANE_GAP = 6;
inline constexpr float ROW_ACTION_WIDTH = 66;
inline constexpr float ROW_ACTION_GAP = 4;
// The room a list's scrollbar takes from its rows.
inline constexpr float SCROLLBAR_ROOM = 8;

// The dialog and its two panes.
struct Layout {
    Box frame;            // the dialog
    Box profile;          // the left pane, under the dialog's title
    Box friends;          // the right pane
    float rowTextWidth;   // the room for a friend's gamertag and status in a row with two actions and a scrollbar
};

// The room for a friend's gamertag and status in a row of the friends pane with actionCount actions, beside a
// scrollbar.
[[nodiscard]] float GetRowTextWidth(const Box &friendsPane, int actionCount);

// The area a question or a notice stands in the middle of, and dims: the whole screen while the profile dialog is
// open, which covers the screen, else the tab's panel, right of the console card.
[[nodiscard]] Box GetQuestionArea(bool profileDialogOpen, const Box &screen, const Box &tabPanel);

// The dialog's largest size: the width a 640-unit screen has room for, and the height of the profile's facts.
inline constexpr float MOST_DIALOG_WIDTH = 616;
inline constexpr float MOST_DIALOG_HEIGHT = 300;

// The dialog on a canvas screenWidth units wide (640 or 854), in the middle of the room between top and bottom, with a
// title titleHeight high: the left pane takes two fifths of its width.
[[nodiscard]] Layout PlaceDialog(float screenWidth, float top, float bottom, float titleHeight);

// --- A friend's row

inline constexpr size_t MOST_FRIENDS = 100;  // live::MAX_FRIENDS

// An entry of the friends list as the dialog shows it: live::Friend's fields that it reads.
struct Entry {
    uint64_t id = 0;
    std::array<char, xodk::live::GAMERTAG_BYTES> gamertag{};
    bool online = false;
    bool requestSent = false;      // the profile asked, and the other user has not answered
    bool requestReceived = false;  // the other user asked
    uint32_t titleId = 0;          // the title the friend runs; 0: unknown or offline
    int titleName = -1;            // that title's place in the dialog's TitleNames; -1: not looked up yet, or no title
};

// Whether the row names a title: a friend who is online, with a title ID. Live's playing flag is not asked: it tells
// play from a title's menus, and a friend in a title's menus is in that title. A user sitting in a dashboard is
// signed in under the dashboard's title ID and reads as in it ("PLAYING XODK DASH").
[[nodiscard]] bool IsInTitle(const Entry &entry);

// What a row's buttons do.
enum class RowAction : uint8_t {
    MESSAGE,  // opens the chat with a friend (live_messages.hpp)
    REMOVE,   // ends a friendship, after a question
    ACCEPT,   // answers a request that was received
    DECLINE,
    CANCEL,   // takes back a request that was sent
};

[[nodiscard]] const char *GetRowActionLabel(RowAction action);

inline constexpr int MOST_ROW_ACTIONS = 2;

// What a row says under the gamertag and which actions it offers, the first at the left.
struct Row {
    const char *status;
    bool lit;      // a friend who is online: the status in the accent
    bool playing;  // status is PLAYING_PATTERN: the title's name goes in place of its "%s" (FillPattern)
    int actionCount;
    std::array<RowAction, MOST_ROW_ACTIONS> actions;
};

// A request received: "REQUEST RECEIVED" with ACCEPT and DECLINE; a request sent: "REQUEST SENT" with CANCEL; a
// friend: "OFFLINE", "ONLINE", or in a title (IsInTitle) "PLAYING %s", with MESSAGE and REMOVE.
[[nodiscard]] Row DescribeRow(const Entry &entry);

// --- The titles friends are in

// The status of a friend in a title, the title's name in place of "%s": one key for a translator.
inline constexpr const char *PLAYING_PATTERN = "PLAYING %s";
// The dash's own name, for a friend whose title is the dash.
inline constexpr const char *OWN_TITLE_NAME = "XODK DASH";

// pattern with name in place of its first "%s" (after it, parted by a space, when pattern has none), into text, whose
// room is kept: a row's status each frame allocates nothing.
void FillPattern(std::string_view pattern, std::string_view name, std::string &text);

// The dialog's heading, the profile's gamertag as stored in place of "%s" ("GAMERTAG: Test Pilot"), and its left
// pane's button, which deletes the profile (live_profiles::Action::DELETE_PROFILE, whose reason line it keeps).
inline constexpr const char *HEADING_PATTERN = "GAMERTAG: %s";
inline constexpr const char *DELETE_BUTTON = "DELETE GAMERTAG";

// A title ID as the eight hex digits a row shows for a title this console cannot name: "4D530004".
inline constexpr size_t TITLE_ID_DIGITS = 8;
[[nodiscard]] std::string_view FormatTitleId(uint32_t titleId, std::span<char, TITLE_ID_DIGITS + 1> text);

// The name a title is shown by, the first there is: its name in the dash's title folders (scanned: the XBE's
// certificate, titles::FindTitleName), the name in the saved data the console holds of it (saved:
// xodk::console::saves::ReadTitleName), the dash's own name for the dash's own title ID, else the ID's hex digits.
[[nodiscard]] std::string ChooseTitleName(uint32_t titleId, std::string_view scanned, std::string_view saved, uint32_t ownTitleId);

// The names of the titles friends were seen in, kept for the dialog's life in fixed buffers, so a list that is read
// again names its titles without reading the disk again. A name is as a row shows it: in capitals.
inline constexpr size_t TITLE_NAME_BYTES = 128;  // a certificate's 40 UTF-16 characters as UTF-8, and the terminator
inline constexpr size_t MOST_TITLE_NAMES = 64;

struct TitleNames {
    struct Slot {
        uint32_t titleId = 0;
        std::array<char, TITLE_NAME_BYTES> name{};
    };

    std::array<Slot, MOST_TITLE_NAMES> slots{};
    size_t count = 0;
};

// The place of a title's name in names, -1 when it is not there.
[[nodiscard]] int FindTitleName(const TitleNames &names, uint32_t titleId);

// Keeps name for a title and returns its place; a name too long for its buffer is cut between two UTF-8 characters.
// -1 when names is full: the caller empties it (count = 0) and names the listed titles again.
[[nodiscard]] int AddTitleName(TitleNames &names, uint32_t titleId, std::string_view name);

// The name at a place; empty for -1.
[[nodiscard]] std::string_view GetTitleName(const TitleNames &names, int place);

// The pane's text for a list without entries.
inline constexpr const char *NO_FRIENDS = "NO FRIENDS";

// The question before a friend is removed: "REMOVE GAMERTAG?".
[[nodiscard]] std::string FormatRemoveQuestion(std::string_view gamertag);

// --- The friends pane

// What the right pane shows.
enum class Phase : uint8_t {
    UNAVAILABLE,        // why the pane cannot be used, and nothing else
    LOGGED_OUT,         // the profile is not logged in: LOG IN, in the left pane, does
    ENTERING_PASSCODE,  // the pass code's four inputs are taken from the pad
    LOGGING_IN,
    LOADING,            // logged in: the list is fetched
    READY,              // the list, and ADD FRIEND
    FAILED,             // the login failed or ended: the step and the reason, and the pane's button tries again
};

// Whether the pane can be used, and its line when it cannot.
struct Availability {
    bool enabled;
    std::string reason;
};

// The profile logs in to the highlighted service (highlighted: its row in services), which lists it, so that service
// is to be the active one (active: the saved service's row, -1 for none), the console registered with it (registered)
// and the network up. The
// reasons, the first that holds: "RECORD NOT VALID" for a profile whose record could not be read, "NO SERVICE" for a
// row beyond the table, "NO FRIENDS SERVICE ON DEFAULT" for Default (the original service is gone), "NO ACTIVE
// SERVICE", "ENABLE NAME TO MANAGE FRIENDS", "CONSOLE NOT REGISTERED WITH NAME", then the network's own reason (live_profiles::GetAvailability).
[[nodiscard]] Availability GetAvailability(const std::vector<live_services::Service> &services, int highlighted, int active, bool recordValid,
                                           bool registered, const live_profiles::Availability &network);

// Whether Live holds the profile's sign-in in this phase: the button in the left pane is then LOG OUT.
[[nodiscard]] bool HoldsSignIn(Phase phase);

// The pane's line while it lists nothing: "LOGGING IN...", "LOADING FRIENDS...", "NOT LOGGED IN", "ENTER PASS
// CODE"; empty for the phases whose line is made elsewhere (UNAVAILABLE's reason, FAILED's step) and for READY.
[[nodiscard]] const char *GetPhaseLine(Phase phase);

// The button under the pane: "ADD FRIEND" while READY, "TRY AGAIN" after a failure; null for the phases without one.
[[nodiscard]] const char *GetPaneButton(Phase phase);

// How long LOADING waits for the list's first change before it shows the list the sign-in found: Live reports
// changes of a watched list, and nothing for a list that is current already.
inline constexpr uint64_t LOAD_WAIT_MILLISECONDS = 3000;

// What the dialog asks of Live after a step of its sign-in.
enum class Command : uint8_t {
    NONE,
    WATCH,        // live::WatchFriends: the sign-in stands
    READ_LIST,    // live::GetFriends: the list is new
    END_SESSION,  // sign out: the sign-in failed or ended, and live::GetSignInResult says why
};

struct Step {
    Phase phase;
    Command command;
};

// What Live reports in a frame.
struct SessionFacts {
    xodk::live::SignInState signIn = xodk::live::SignInState::SIGNED_OUT;
    bool listChanged = false;          // FRIENDS_CHANGED came
    uint64_t loadingMilliseconds = 0;  // since LOADING began
};

// The phase after phase for what Live reports: SIGNING_IN goes to LOADING with WATCH once signed in; LOADING to READY
// with READ_LIST at the list's first change or after LOAD_WAIT_MILLISECONDS; READY reads the list again at each
// change; and a sign-in that failed or ended takes each of the three to FAILED with END_SESSION. The other phases
// hold no sign-in and stay.
[[nodiscard]] Step GetNextStep(Phase phase, const SessionFacts &facts);

// --- The focus

// What the dialog's highlight is on.
enum class Area : uint8_t {
    STAY,     // the left pane's STAY LOGGED IN, over LOG IN
    LOGIN,    // the left pane's LOG IN or LOG OUT
    PROFILE,  // the left pane's DELETE, right of it
    ROW,      // an action of a row
    BUTTON,   // the right pane's button
};

struct Focus {
    Area area = Area::PROFILE;
    int row = 0;     // the row of the right pane, kept while the highlight is elsewhere
    int action = 0;  // the row's action, from the left

    bool operator==(const Focus &other) const = default;
};

// The rows of the right pane the highlight can be on: the friends, each with its actions, or the INBOX tab's users
// (live_messages::Conversation), each of which is one thing to press.
class PaneRows {
public:
    PaneRows() = default;
    template <typename Entries>
        requires std::convertible_to<const Entries &, std::span<const Entry>>
    PaneRows(const Entries &friends) : friends(friends)
    {
    }

    [[nodiscard]] static PaneRows OfConversations(size_t count);
    [[nodiscard]] int GetCount() const;
    [[nodiscard]] int GetActionCount(int row) const;

private:
    std::span<const Entry> friends;
    size_t conversationCount = 0;
};

// focus made valid for the dialog: on a row only while there are rows, on the button only while the pane has one, on an
// action the row has, and on LOG IN and STAY LOGGED IN only while they can be pressed (canLogin, canStay); else on the
// pane's button, on LOG IN, or on DELETE.
[[nodiscard]] Focus ClampFocus(Focus focus, const PaneRows &paneRows, bool hasButton, bool canLogin, bool canStay = false);

// Moves the highlight: up and down along the rows and from the last one to the pane's button and back; left and right
// along a row's actions; left from a row's first action and from the button to DELETE, and right from DELETE back
// into the right pane (the row it left, else the button); left from DELETE to LOG IN and back; up from both to STAY
// LOGGED IN, down from it to LOG IN, and right from it into the right pane.
void MoveFocus(Focus &focus, live_profiles::Direction direction, const PaneRows &paneRows, bool hasButton, bool canLogin, bool canStay = false);

// The focus after the list was read again: on the row of the user it was on (focusedUser; 0 for none) when the list
// still has it, else clamped.
[[nodiscard]] Focus KeepFocus(Focus focus, uint64_t focusedUser, std::span<const Entry> friends, bool hasButton, bool canLogin,
                              bool canStay = false);

// Whether STAY LOGGED IN can be pressed: ticked (stays), always, to take it back; else while LOG IN can be, for a
// profile without a pass code.
[[nodiscard]] bool CanStay(bool stays, bool canLogin, bool hasPasscode);

// --- What arrives for the gamertag

// Something another user sent that waits for the gamertag's answer: a friend request or an invitation to play.
struct Arrival {
    uint64_t user = 0;
    std::string gamertag;
    bool isInvite = false;
    uint64_t inviteTime = 0;  // tells a second invitation of a user from the first
    uint32_t titleId = 0;     // the invitation's title
};

// Those of waiting that were not in seen, in their order; seen becomes waiting, so one that was answered and is sent
// again is new again.
[[nodiscard]] std::vector<Arrival> TakeNewArrivals(std::vector<Arrival> &seen, const std::vector<Arrival> &waiting);

// The toasts for arrivals: one for each kind, "FRIEND REQUEST FROM WINGMATE" and "WINGMATE INVITES YOU TO PLAY NAME"
// (the title's name in titleNames, at the arrival's place), or for several "3 FRIEND REQUESTS" and "2 GAME INVITES".
[[nodiscard]] std::vector<std::string> FormatArrivals(const std::vector<Arrival> &arrivals, const std::vector<std::string> &titleNames);


// --- Changes and failures

// What the profile asks of its friends list.
enum class Change : uint8_t {
    NONE,
    REMOVE,
    ACCEPT,
    DECLINE,
    CANCEL,
    REQUEST,  // a request by gamertag: ADD FRIEND
};

[[nodiscard]] Change GetChange(RowAction action);

// The line over the pane's button while a request by gamertag waits for its verdict or a change runs: "SENDING
// REQUEST...", "UPDATING..."; empty for neither.
[[nodiscard]] const char *GetStatusLine(bool requesting, Change running);

// The notice's title for a change that failed: "NOT REMOVED", "NOT ACCEPTED", "NOT DECLINED", "NOT CANCELLED",
// "REQUEST NOT SENT".
[[nodiscard]] const char *GetFailureTitle(Change change);

// The titles of the pane's failures.
inline constexpr const char *LOGIN_FAILED = "LOGIN FAILED";
inline constexpr const char *LOGGED_OUT = "LOGGED OUT";
inline constexpr const char *FRIENDS_NOT_LOADED = "FRIENDS NOT LOADED";
inline constexpr const char *WRONG_PASSCODE = "WRONG PASS CODE";

// Why a sign-in or a change failed, in a few words: the friends list's own cases ("UNKNOWN GAMERTAG", "FRIENDS LIST
// FULL", "ALREADY IN FRIENDS LIST"), the sign-in's ("WRONG PASS CODE", "LOGGED IN ON ANOTHER CONSOLE"), the words
// ADD and RECOVER use for what they share ("CONSOLE CLOCK WRONG", "CONSOLE REGISTRATION FAILED", "SERVICE
// NOT REACHABLE"), the service's code for a refusal ("SERVICE REFUSED (0x80151234)"), and for any other result Live's
// own words (description, from live::DescribeResult) after "FAILED: ". Never empty.
[[nodiscard]] std::string DescribeFailure(Change change, xodk::live::Result result, uint32_t serviceCode, std::string_view description);

// What a sign-in that failed leaves to tell beside its result (live::Diagnostics), for the debug output: the screen
// and the activity log show the reason alone. No key and no address is among it.
struct SignInFacts {
    uint32_t detailCode = 0;           // the cause as the service's own client library numbers it (0x801519xx), or 0
    int32_t ticketServerError = 0;     // the Kerberos error that ended the sign-in, or 0
    uint32_t ticketRequests = 0;       // datagrams sent to the ticket servers
    uint32_t gatewayRequests = 0;      // datagrams sent to the gateway
    uint32_t unheededErrors = 0;       // the ticket servers' errors that named no request and were not acted on
    int32_t unheededErrorCode = 0;     // the Kerberos error code of the last of them
    uint32_t unreadReplies = 0;        // the ticket servers' datagrams that could not be used and counted as no answer
    uint8_t unreadReplyType = 0;       // the first byte of the last of them
};

// The facts as one line for the debug output, never drawn: "detail code 0x80151909, ticket server error 0, 7 ticket
// and 0 gateway datagrams sent, 0 errors not acted on (last 0), 6 replies not understood (first byte 0x7E)".
[[nodiscard]] std::string FormatSignInDetails(const SignInFacts &facts);

// The reason of a sign-in that found no service although a ticket server answered, in a form the sign-in cannot
// read: "SERVICE REPLY NOT UNDERSTOOD", in place of "SERVICE NOT REACHABLE". Empty for any other result, and when no
// reply was counted as not understood.
[[nodiscard]] std::string DescribeUnreadReplies(xodk::live::Result result, uint32_t unreadReplies);

// The reason of a sign-in that failed for its machine account on a console whose stored machine account is another
// service's: "CONSOLE SET UP FOR INSIGNIA.LIVE", with that account's domain. It is what a console without credentials
// of its own reads, and a refused console whose service has no name to say (live_profiles::DescribeNotRegistered
// names the service that refused where it has one). Empty when the result is not the machine
// account's (CONSOLE_NOT_REGISTERED, NO_CONSOLE_CREDENTIALS), when either domain is not known, and when the two are
// the same without regard to case.
[[nodiscard]] std::string DescribeOtherService(xodk::live::Result result, std::string_view machineDomain, std::string_view profileDomain);

}  // namespace dash::live_friends
