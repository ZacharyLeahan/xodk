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

// The domain of the service ADD and RECOVER work at: the one XODK's own service writes into its profiles. The
// service is known by this domain in xodk_dash.ini's table (case ignored), not by its name, so a renamed line keeps
// working. Another service's profiles are made and recovered with that service's own dashboard or site.
inline constexpr std::string_view ADD_SERVICE_DOMAIN = "team-assembly.com";

[[nodiscard]] const char *GetActionLabel(Action action);

// Whether an action can be pressed, and the line shown over the buttons when it cannot.
struct ActionState {
    bool enabled;
    std::string hint;  // why not, in capitals; empty while enabled, and for an action that gives no reason
};

// The actions act for the highlighted service (highlighted: its row in services), and only while it is the active
// one, the service the console's network uses (active: the saved service's row, -1 when the saved DNS servers are no
// service's). A reason names the one action it is for. The reasons, the first that holds: ADD and RECOVER need the
// highlighted service to be the one whose domain is ADD_SERVICE_DOMAIN ("USE NAME TO ADD", "USE NAME TO RECOVER" with
// another service's name; no line for Default, the original service, which is gone); all three need an active
// service ("NO ACTIVE SERVICE") and the highlighted one to be it ("ENABLE NAME TO ADD", "... TO RECOVER", "... TO
// DELETE").
[[nodiscard]] ActionState GetActionState(Action action, const std::vector<live_services::Service> &services, int highlighted, int active);

// The question before a service is enabled (made the console's active one), and the line under it.
[[nodiscard]] std::string FormatEnableQuestion(std::string_view serviceName);
inline constexpr const char *ENABLE_DETAIL = "THE NETWORK RESTARTS.";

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

// --- What the panel says

// A profile's row where domains are shown (ShowsDomains): the gamertag and, in brackets after it, the domain, both as
// stored: "TheAngel (insignia.live)"; the gamertag alone for a profile without a domain. Where that is wider than width, the bracket part is shortened
// ("TheAngel (insig..)"), never the gamertag: when not even "(..)" fits, the gamertag stands alone. measure gives a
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

}  // namespace dash::live_profiles
