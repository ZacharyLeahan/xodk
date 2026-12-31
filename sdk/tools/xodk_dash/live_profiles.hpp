// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The XBOX LIVE tab's profiles panel, right of its services (live_services.hpp): the console's stored Xbox Live users
// that are the highlighted service's (by the domain in each profile), and two actions under the list, ADD and RECOVER,
// which act for the highlighted service. A on a profile's row opens the profile dialog (live_friends.hpp), which
// shows the profile's facts and has its DELETE. Everything here is the panel's logic on plain values: whether the
// network lets the tab be used, which profiles a service lists, where a press of the D-pad takes the highlight, which
// actions the highlighted and the active service allow, what a row and the dialogs say, and how the
// tab's panel is split in two, so it is tested on the PC (tests/xodk_dash_host). The disk is read and written through
// <xodk/live/live.hpp> by main.cpp, and screen.cpp draws.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/live/live.hpp>
#include "live_services.hpp"

namespace dash::live_profiles {

// --- The two panes

enum class Pane : uint8_t {
    SERVICE,   // the left panel: the services
    PROFILES,  // the right panel: the highlighted service's profiles and the actions
};

// The tab's panel split in two side by side.
struct Split {
    float leftX;
    float leftWidth;
    float rightX;
    float rightWidth;
};

// Two panels of one width in a panel that starts at x and is width wide: inset from its edges, with gap between them.
[[nodiscard]] Split SplitPanel(float x, float width, float inset, float gap);

// --- Whether the tab can be used

// What the dash knows of its network, as its console card shows it.
struct NetworkFacts {
    bool running;        // the network has started: the console has its address
    bool stopped;        // the network was stopped for a launch
    bool cableOut;       // it runs, and its card reports no link
    bool manualAddress;  // the console's settings give a fixed address (else DHCP)
};

// Whether the tab's panels take presses, and the line shown over them when they do not.
struct Availability {
    bool enabled;
    const char *reason;  // why not, in the words of the console card; empty while enabled
};

// The tab works while the network runs with a cable in. Else: "NO CABLE" for a running network without link, "NO
// NETWORK" for a stopped one, and while it starts or starts again "APPLYING STATIC ADDRESS" or "WAITING FOR DHCP"
// (a cable that is out before the console has an address shows as the wait).
[[nodiscard]] Availability GetAvailability(const NetworkFacts &network);

// --- A service's profiles

// A stored user as the panel shows it: live::StoredUserDetails in plain values, with whether its record was read.
struct Profile {
    uint64_t id = 0;
    std::string gamertag;
    bool requiresPasscode = false;
    bool verified = false;        // its record was read whole and its signature checked
    std::string domain;
    std::string realm;
    int slot = 0;                 // the account slot on the hard disk, from 0
    uint64_t lastSignInTime = 0;  // a FILETIME by the console's clock; 0: none is kept
};

// The profiles (their places in profiles, in its order) the service on row lists: a service with a domain those that
// hold it (case ignored); Default those of the original service (live_services::ORIGINAL_DOMAIN); a service without a
// domain in the table the unmatched ones, whose domain is neither a service's in the table nor that one, a profile without a
// domain among them. None for a row beyond the table.
[[nodiscard]] std::vector<int> ListServiceProfiles(const std::vector<Profile> &profiles, const std::vector<live_services::Service> &services,
                                                   int row);

// Whether the rows of the service on row show each profile's domain in brackets: the list of a service without a
// domain, where the domains differ.
[[nodiscard]] bool ShowsDomains(const std::vector<live_services::Service> &services, int row);

// The panel's heading, whichever service is highlighted.
inline constexpr const char *HEADING = "REGISTERED GAMERTAGS";

// The list's text while the highlighted service has no profile on the console.
inline constexpr const char *NO_PROFILES = "NO PROFILES";

// --- The actions

// A profile's actions: ADD and RECOVER under the list, in the order they stand in, and the profile dialog's DELETE.
enum class Action : uint8_t {
    ADD,
    RECOVER,
    DELETE_PROFILE,
};
// The actions under the list.
inline constexpr int ACTION_COUNT = 2;

// The domain of the service ADD works at: the one XODK's own service writes into its profiles. The service is known
// by this domain in xodk_dash.ini's table (case ignored), not by its name, so a renamed line keeps working. Another
// service's profiles are made with that service's own dashboard or site; RECOVER works at every service the table
// lists with a domain, and at this one also registers the console inside its flow.
inline constexpr std::string_view ADD_SERVICE_DOMAIN = "team-assembly.com";

// The reason of a button the highlighted service has not (ADD at any service but that one; RECOVER at Default and at
// a service listed without a domain): it is dim, and says so while it has the focus.
inline constexpr const char *NOT_SUPPORTED = "NOT CURRENTLY SUPPORTED";

[[nodiscard]] const char *GetActionLabel(Action action);

// Whether an action can be pressed, and the line shown over the buttons when it cannot.
struct ActionState {
    bool enabled;
    std::string hint;  // why not, in capitals; empty while enabled, and for an action that gives no reason
    bool unsupported = false;  // the highlighted service has no such action: the hint is NOT_SUPPORTED, in the warning colour
    bool accountBlocked = false;  // the console's account is not this service's, or is being set up: the hint says so,
                                  // in the warning colour too
};

// What the console's account is to the active service, for RECOVER at a service other than the one ADD works at:
// that service takes the request from a console it knows alone.
struct AccountState {
    bool matches = true;  // the stored account's domain is the active service's
};

// The actions act for the highlighted service (highlighted: its row in services), and only while it is the active
// one, the service the console's network uses (active: the saved service's row, -1 when the saved DNS servers are no
// service's). A reason names the one action it is for. ADD needs the highlighted service to be the one whose domain
// is ADD_SERVICE_DOMAIN, and RECOVER one that has a domain in the table: for any other (for RECOVER, Default and a
// service listed without a domain) the action is unsupported ("NOT CURRENTLY SUPPORTED"). Then, the first that holds:
// all three need an active service ("NO ACTIVE SERVICE") and the highlighted one to be it ("ENABLE NAME TO ADD",
// "... TO RECOVER", "... TO DELETE"). RECOVER at an active service other than the one ADD works at also needs the
// console's account to be that service's: while it is another's, none or unread, the reason is "CONSOLE NOT
// REGISTERED WITH NAME" (while the service is asked for the account the tab takes no press at all). The service ADD works at registers a
// console inside its ADD and RECOVER: its two buttons do not go by the account.
[[nodiscard]] ActionState GetActionState(Action action, const std::vector<live_services::Service> &services, int highlighted, int active,
                                         const AccountState &account = {});

// The question before a service is enabled (made the console's active one), and the line under it.
[[nodiscard]] std::string FormatEnableQuestion(std::string_view serviceName);
inline constexpr const char *ENABLE_DETAIL = "THE NETWORK RESTARTS.";

// --- REGISTER and UNREGISTER

// The button at the right of each service's row but Default's: REGISTER, in green, while the console is not registered
// with the service, and UNREGISTER, in orange, while it is. Only the active service's can be selected and pressed; the
// others' are dim. The dash registers a console by this button alone (and
// inside ADD and RECOVER at the service with ADD_SERVICE_DOMAIN): not as a service is enabled, and not as it starts.
// UNREGISTER removes what this console holds of the service, its machine account and its gamertags; the service itself
// is not told.
inline constexpr const char *REGISTER_BUTTON = "REGISTER";
inline constexpr const char *UNREGISTER_BUTTON = "UNREGISTER";
inline constexpr float REGISTRATION_BUTTON_WIDTH = 86;  // the longer text in the narrow panel of a 640-unit screen

// Whether the service's row has the button: a service with a domain, which its account and gamertags are known by. Not
// Default, and not a service listed without a domain.
[[nodiscard]] bool OffersRegistration(const live_services::Service &service);

// Whether the console is registered with the service: it holds a machine account of its domain. registeredDomains has
// the domains it holds one for.
[[nodiscard]] bool IsRegistered(const live_services::Service &service, const std::vector<std::string> &registeredDomains);

// Whether the button of the service on row can be selected and pressed: the service has one and is the active one
// (active: its row, -1 for none).
[[nodiscard]] bool CanPressRegistration(const std::vector<live_services::Service> &services, int row, int active);

// The question before the console is registered.
[[nodiscard]] std::string FormatRegisterQuestion(std::string_view serviceName);

// The warning before UNREGISTER: the question, the line under it, and the line in the warning's colour that says how many
// gamertags go too ("ALL GAMERTAGS FOR THIS SERVICE WILL ALSO BE DELETED (2)."), empty when the console has none.
[[nodiscard]] std::string FormatUnregisterQuestion(std::string_view serviceName);
inline constexpr const char *UNREGISTER_DETAIL = "REMOVES THIS CONSOLE'S REGISTRATION.";
[[nodiscard]] std::string FormatUnregisterAlert(size_t gamertags);

// The activity log's line once it is done: "console unregistered from Insignia, 2 gamertags deleted".
[[nodiscard]] std::string DescribeUnregistered(std::string_view serviceName, size_t gamertags);

// --- The selection

// Where the profiles panel's highlight is: a profile's row (its place in the highlighted service's list), which keeps
// its place while the actions are highlighted, or one of the actions under the list (ADD, RECOVER).
struct Selection {
    int profile = 0;
    bool onActions = false;
    int action = 0;  // an Action's number

    bool operator==(const Selection &other) const = default;
};

enum class Direction : uint8_t {
    UP,
    DOWN,
    LEFT,
    RIGHT,
};

// selection made valid for a list of profileCount profiles: the profile inside the list, and on the actions when the
// list is empty.
[[nodiscard]] Selection ClampSelection(Selection selection, int profileCount);

// The highlight as the panel takes the focus from the services: the list's first row, or the first action when the
// list is empty.
[[nodiscard]] Selection EnterSelection(int profileCount);

// Moves the highlight in the profiles panel: up and down along the list and from its last row to the actions and
// back, left and right along the actions. Returns true when the press leaves the panel for the services instead:
// left on a profile's row, and left on the first action.
[[nodiscard]] bool MoveSelection(Selection &selection, Direction direction, int profileCount);

// --- LOG IN and LOG OUT

// The button in a profile's dialog: LOG IN, in green, or LOG OUT, in orange, while the profile is logged in.
inline constexpr const char *LOGIN_BUTTON = "LOG IN";
inline constexpr const char *LOGOUT_BUTTON = "LOG OUT";
inline constexpr float LOGIN_BUTTON_WIDTH = 66;
// A row's second line while its profile logs in and once it is.
inline constexpr const char *LOGGING_IN_TEXT = "LOGGING IN...";
inline constexpr const char *LOGGED_IN_TEXT = "LOGGED IN";

// The check box over LOG IN: the dash logs the gamertag in as it starts with the gamertag's service active. One
// gamertag of a service at a time has it, and none with a pass code, which only a person enters: its box says so.
inline constexpr const char *STAY_LABEL = "STAY LOGGED IN";
inline constexpr const char *STAY_LABEL_PASSCODE = "STAY LOGGED IN (PASS CODE SET)";

// The gamertag as xodk_dash.ini names it for that: with its domain, "TestPilot@example.net". Two are compared without
// regard to case.
[[nodiscard]] std::string FormatAddress(const Profile &profile);

// Whether addresses, the gamertags that stay logged in, name the profile.
[[nodiscard]] bool StaysLoggedIn(const std::vector<std::string> &addresses, const Profile &profile);

// addresses with the profile in the place of its domain's one (stays), or without it.
[[nodiscard]] std::vector<std::string> ChangeStay(const std::vector<std::string> &addresses, const Profile &profile, bool stays);

// addresses without those that name none of profiles: the gamertags were deleted.
[[nodiscard]] std::vector<std::string> DropDeletedStays(const std::vector<std::string> &addresses, const std::vector<Profile> &profiles);

// The profile that is logged in as the dash starts: the one of the service on row active that addresses name, unless it
// has a pass code. Its place in profiles, or -1.
[[nodiscard]] int FindLoginAtStart(const std::vector<Profile> &profiles, const std::vector<live_services::Service> &services, int active,
                                   const std::vector<std::string> &addresses);

// The toasts of a login and of its end, over every tab: "TESTPILOT LOGGED IN".
[[nodiscard]] std::string FormatLoggedIn(std::string_view gamertag);
[[nodiscard]] std::string FormatLoggedOut(std::string_view gamertag);
[[nodiscard]] std::string FormatLoginFailed(std::string_view gamertag);

// The two lines at the screen's top right: LIVE, over the gamertag that is logged in and its service
// ("(TestPilot@Insignia)", as stored) or, dim, over LOGIN_INACTIVE.
inline constexpr const char *LOGIN_HEADING = "LIVE";
inline constexpr const char *LOGIN_INACTIVE = "(Inactive)";
[[nodiscard]] std::string FormatLoginLine(std::string_view gamertag, std::string_view serviceName);

// The question before a login that logs another gamertag out: "LOG IN TO INSIGNIA USING TESTPILOT?".
[[nodiscard]] std::string FormatLoginQuestion(std::string_view serviceName, std::string_view gamertag);

// Under it: that gamertag ("LOGS OUT WINGMATE.").
[[nodiscard]] std::string FormatLoginDetail(std::string_view loggedIn);

// --- What the panel says

// A profile's row where domains are shown (ShowsDomains): the gamertag and, in brackets after it, the domain, both as
// stored: "TestPilot (insignia.live)"; the gamertag alone for a profile without a domain. Where that is wider than width, the bracket part is shortened
// ("TestPilot (insig..)"), never the gamertag: when not even "(..)" fits, the gamertag stands alone. measure gives a
// text's width in the units of width.
[[nodiscard]] std::string FormatProfileRow(std::string_view gamertag, std::string_view domain, float width,
                                           float (*measure)(std::string_view text));

// The dim line under a profile's gamertag: "PASS CODE SET" or "NO PASS CODE".
[[nodiscard]] const char *DescribePasscode(bool requiresPasscode);

// A user's id as sixteen hex digits: "0009000000000ABC".
[[nodiscard]] std::string FormatUserId(uint64_t id);

// A sign-in time as "2026-03-09 17:42 UTC" (the console's clock keeps UTC); "NEVER" for 0.
[[nodiscard]] std::string FormatSignInTime(uint64_t time);

// A fact of a profile as the profile dialog lists it: its name and its value ("USER ID", "0009000000000ABC").
struct Fact {
    std::string label;
    std::string value;
};

// The profile dialog's facts, in the order shown: the gamertag as stored, the user's id, domain, the service of
// services whose domain that is ("SERVICE", "INSIGNIA"; none when it is no service's), realm, pass code (SET or NONE,
// never its inputs), account slot (counted from 1, as "3 OF 8"), last sign-in and whether the record is valid. A
// profile whose record could not be read has its gamertag, its id and "RECORD", "NOT VALID" only.
[[nodiscard]] std::vector<Fact> ListProfileFacts(const Profile &profile, const std::vector<live_services::Service> &services);

// The delete question's lines: the title "DELETE GAMERTAG?" and what is said under it.
[[nodiscard]] std::string FormatDeleteQuestion(std::string_view gamertag);
inline constexpr const char *DELETE_DETAIL = "REMOVES THE PROFILE FROM THIS CONSOLE.";

// --- The console's account

// The services panel's second section, under the list of services: its heading, and what its line says without an
// account.
inline constexpr const char *CONSOLE_ACCOUNT_HEADING = "CONSOLE ACCOUNT";
inline constexpr const char *NO_CONSOLE_ACCOUNT = "NONE";
inline constexpr const char *CONSOLE_ACCOUNT_NOT_READABLE = "NOT READABLE";

// The section's line: the console's machine account as its service sees it.
struct ConsoleAccountLine {
    std::string text;        // "SN.987654321098@XB.LIVE", or NO_CONSOLE_ACCOUNT, or CONSOLE_ACCOUNT_NOT_READABLE
    bool isAccount = false;  // the text is an account's, which is shown as it is; else words, which are translated
    std::string domain;      // the account's domain as stored; empty without an account
};

// The domain the machine accounts of a service carry, as far as the dash knows it: a listed service's is its line's
// domain. Empty for a service listed without one and for Default, whose service is whatever the network's own DNS
// servers lead to: the dash has nothing to compare the console's account with, and leaves the account alone.
[[nodiscard]] std::string GetAccountDomain(const live_services::Service &service);

// Whether the console's account is the active service's: what the line at the tab's foot says, so that the person
// sees before starting a title whether it will sign in.
enum class ConfigStatus : uint8_t {
    UNKNOWN,        // nothing to say: no service is active, or no account is stored or read
    OK,             // the stored account's domain is the active service's, without regard to case
    MISMATCH,       // an account is stored whose domain is another
    NOT_VALIDATED,  // an account is stored, and the active service (Default, or one listed without a domain) has no
                    // domain to compare it with
};

inline constexpr const char *CONFIG_OK = "XBOX LIVE SERVICE CONFIG OK";
inline constexpr const char *CONFIG_MISMATCH = "CONSOLE ACCOUNT DOES NOT MATCH SERVICE";
inline constexpr const char *CONFIG_NOT_VALIDATED = "CONSOLE ACCOUNT NOT VALIDATED";

// hasActiveService says whether a row of the services is active; accountDomain is the stored account's (empty
// without one), activeDomain the active service's (GetAccountDomain).
[[nodiscard]] ConfigStatus JudgeConfig(bool hasActiveService, std::string_view accountDomain, std::string_view activeDomain);

// --- Setting the console's account up for the active service

// What the tab's panels say, veiled as they are without a network, while the dash asks the active service for the
// console's account.
inline constexpr const char *SETTING_UP_TEXT = "SETTING UP CONSOLE ACCOUNT...";

// The tab's panels: veiled without a network, with the network's reason; else veiled while the dash works on the
// console's account, with busyText, the work under way (SETTING_UP_TEXT, or a registration's text); else in use. The
// network's reason comes first. busyText is null or empty for no work, and stays valid while the result is used.
[[nodiscard]] Availability GetTabAvailability(const Availability &network, const char *busyText);

// How long REGISTER waits for a network that is down for a moment. When it is not up by then, nothing is asked.
inline constexpr uint64_t ACCOUNT_SETUP_WAIT_MS = 30000;
// The most the whole work takes from its first request on, a registration and the requests after it included: past
// it the work is ended, and the tab is in use again.
inline constexpr uint64_t ACCOUNT_SETUP_LIMIT_MS = 120000;

// Whether REGISTER has an account to ask the active service for: the service has a domain (activeDomain; Default and a
// service listed without one have none), the console's store was read (storeRead), and the stored account's domain
// (accountDomain; empty for none stored) is not the service's.
[[nodiscard]] bool NeedsAccountSetup(bool storeRead, std::string_view accountDomain, std::string_view activeDomain);

// Whether line comes from a store that was read: it is an account's, or there is none.
[[nodiscard]] bool IsStoreRead(const ConsoleAccountLine &line);

// What can happen on the dash while the work runs or waits for the network. The tab itself takes no press meanwhile.
enum class Activity : uint8_t {
    CHANGE_TAB,        // LT and RT: the work goes on behind another tab
    START_TITLE,
    CHANGE_NETWORK,    // the IP ADDRESS tab's settings are applied: the network restarts
    REMOTE_LAUNCH,     // a launch the PC asks for
    EXIT_DASH,         // the EXIT tab's actions
    NETWORK_DOWN,      // the cable is out or the network stopped
};

// Whether an activity ends the work first: everything but a change of tab.
[[nodiscard]] bool CancelsAccountSetup(Activity activity);

// The activity log's line for the request's end, with the service's name as the tab shows it: "console account set
// for XB LIVE" (SUCCESS), "XB LIVE gave this console no account" (CONSOLE_NOT_REGISTERED, NO_CONSOLE_CREDENTIALS),
// "XB LIVE not reachable" (SERVICE_UNREACHABLE, NO_NETWORK, CONNECTION_LOST: a service that sent nothing), "console account setup for XB LIVE
// cancelled", "console account setup for XB LIVE not finished in time" (TIMED_OUT), and for any other result
// "console account not set for XB LIVE: " with Live's words.
[[nodiscard]] std::string DescribeAccountSetup(xodk::live::Result result, std::string_view serviceName, std::string_view description);

// What the tab's foot and a failure's reason say once a service has refused the console or does not know it (Live's
// CONSOLE_NOT_REGISTERED): "CONSOLE NOT REGISTERED WITH XB LIVE", with the service's name as the tab shows it, in
// capitals. Empty for any other result, and without a name.
[[nodiscard]] std::string DescribeNotRegistered(xodk::live::Result result, std::string_view serviceName);

// The line for a status: CONFIG_OK, CONFIG_MISMATCH, CONFIG_NOT_VALIDATED, or nullptr for UNKNOWN, which shows no line.
[[nodiscard]] const char *GetConfigLine(ConfigStatus status);

// What enabling a service does to the console's account, by what live::UseConsoleAccount answered, for the log:
// "console account set for xb.live", "no console account kept for xb.live", "console account not set for xb.live:
// REASON" with Live's words.
[[nodiscard]] std::string DescribeAccountSwitch(xodk::live::Result used, std::string_view domain, std::string_view description);

// The line for what live::GetConsoleAccount read: the name, "@" and the domain in capitals (the name alone for an
// account without a domain) for SUCCESS, NONE for NO_ACCOUNT, NOT READABLE for any other result.
[[nodiscard]] ConsoleAccountLine FormatConsoleAccount(xodk::live::Result read, std::string_view name, std::string_view domain);

// The height the section takes under the list of services: the gap over it, its heading's row, a gap, its line and
// the room under the line.
[[nodiscard]] float GetConsoleAccountHeight(float headingHeight, float textHeight);

// The height of the list of services: its rows', or what the panel has left for them between the list's top and the
// panel's foot once the lines under the list (linesHeight) and the console's account have their room, when the rows
// need more. The list then scrolls and the section under it stays in view. Never below one row.
[[nodiscard]] float GetServiceListHeight(int rows, float rowHeight, float available, float linesHeight, float accountHeight);

}  // namespace dash::live_profiles
