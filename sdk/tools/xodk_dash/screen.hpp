// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The dash's screen: the XODK logo over "DEBUG DASHBOARD", flat panels with one-unit edges on a plain dark green
// background, status lamps and the button legend at the bottom, drawn on the GPU with the SDK's canvas and widgets
// (<xodk/ui/ui.hpp>) in Vegur Regular, on a canvas 480 units tall: 640 wide at 480p, 854 at 720p (when the console
// offers it).
//
// Under the logo, a panel with the console's address (FTP) and the debugger's (DEBUGGER); under it six tabs, each with
// the rest of the screen to itself: TITLES (each title folder's titles), XBOX LIVE (two panels: the Xbox Live service the
// console signs in to, chosen by its DNS servers, and the stored Xbox Live profiles of the highlighted service with
// their actions; a profile opens in a dialog with its facts and its friends), IP ADDRESS (the console's network settings and
// the debugger's address, typed on the on-screen keyboard), EXTENSIONS (OXOS's kernel extensions and their states, each
// turned on or off with its radio buttons), ACTIVITY LOG and EXIT (dashboard, reboot, power off); the console card with
// its lamps beside them all, and the dash's version under the tabs' box.

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <xodk/network/network.hpp>
#include <xodk/ui/ui.hpp>
#include "address_settings.hpp"
#include "extensions.hpp"
#include "live_friends.hpp"
#include "live_profiles.hpp"
#include "live_services.hpp"
#include "titles.hpp"

namespace dash::screen {

enum class Tab : uint8_t {
    TITLES,
    LIVE,
    ADDRESS,
    EXTENSIONS,
    LOG,
    EXIT,
};
inline constexpr int TAB_COUNT = 6;

// The EXIT tab's buttons: OXOS's Boot Manager first when the console has it (ListExitActions).
enum class ExitAction : uint8_t {
    BOOT_MANAGER,
    DASHBOARD,
    REBOOT,
    POWER_OFF,
};

// Where OXOS keeps its Boot Manager.
inline constexpr const char *BOOT_MANAGER_PATH = "C:\\OXOS\\apps\\oxos_boot_manager.xbe";

// The IP ADDRESS tab's rows: the console's mode and its five addresses (address_settings::Address, one row each), the
// debugger's mode and address (shown only when oxos_gdb is installed), the buttons.
inline constexpr int MODE_ROW = 0;
inline constexpr int FIRST_ADDRESS_ROW = 1;
inline constexpr int DEBUGGER_MODE_ROW = FIRST_ADDRESS_ROW + address_settings::ADDRESS_COUNT;
inline constexpr int DEBUGGER_ADDRESS_ROW = DEBUGGER_MODE_ROW + 1;
inline constexpr int BUTTONS_ROW = DEBUGGER_ADDRESS_ROW + 1;
inline constexpr int ADDRESS_ROW_COUNT = BUTTONS_ROW + 1;

// The columns of a row with two choices: a mode row's DHCP and STATIC, an extension's ON and OFF, and the buttons'
// APPLY and RESET (with no change pending, the IP ADDRESS tab's one button, RESTART NETWORK).
inline constexpr int FIRST_COLUMN = 0;
inline constexpr int SECOND_COLUMN = 1;

// What the IP ADDRESS tab shows and edits.
struct AddressEditor {
    address_settings::Editable values{};                // the console's, as edited
    address_settings::Editable saved{};                 // the console's as saved
    address_settings::DebuggerAddress debugger{};       // the debugger's, as edited
    address_settings::DebuggerAddress savedDebugger{};  // the debugger's as its settings file has it
    bool showDebugger = false;            // oxos_gdb is installed: its rows are shown
    int row = MODE_ROW;
    int column = FIRST_COLUMN;            // the highlighted choice on a mode row or the buttons row
    bool editing = false;                 // an address row is open: typed in its text box on the IPv4 keyboard
    xodk::ui::TextBoxState box;           // the address as typed
    xodk::ui::KeyboardState keyboard;
    xodk::ui::Toast toast;                // why enter did not take what was typed
};

// Whether the tab holds changes not applied yet.
[[nodiscard]] inline bool IsChanged(const AddressEditor &editor)
{
    return editor.values != editor.saved || editor.debugger != editor.savedDebugger;
}

// A text being typed on the widgets' modal keyboard, over whatever tab is shown.
struct TextEntry {
    bool open = false;
    xodk::ui::KeyboardState keyboard;  // its title names what is typed
    xodk::ui::TextBoxState box;
};

// A page of text fields with a button, as the widgets' modal form page, over whatever tab is shown (ADD's and
// RECOVER's pages). The fields point into boxes, which stays as it is while the page is open.
struct FormPage {
    bool open = false;
    std::string title;
    std::vector<xodk::ui::TextBoxState> boxes;  // each text field's text, in the fields' order
    std::vector<xodk::ui::Field> fields;        // the text fields, then the button
    int selected = 0;                           // the selected field
    std::string line;                           // under the rows: why the button cannot be pressed, or what the
                                                // highlighted empty field looks like; empty for none
    bool lineIsHint = false;                    // the line is such a hint: drawn dim, not as a warning
};

// The XBOX LIVE tab's profile dialog over the screen (live_friends.hpp): a profile's facts and DELETE at the left,
// its friends at the right. The texts are made as the dialog opens and as its state changes, never in a frame.
struct ProfileDialog {
    bool open = false;
    std::string heading;                     // the dialog's heading: "GAMERTAG: " and the gamertag as stored
    std::vector<live_profiles::Fact> facts;  // the left pane's lines
    live_profiles::ActionState deleteState;  // whether DELETE can be pressed, and why not
    live_friends::Phase phase = live_friends::Phase::UNAVAILABLE;  // what the right pane shows
    std::string line;                        // the right pane's line while it lists nothing: why, or what it waits for
    std::string detail;                      // under that line: a failure's reason
    const char *status = "";                 // over the pane's button: a request that runs ("SENDING REQUEST...")
    std::array<live_friends::Entry, live_friends::MOST_FRIENDS> friends{};  // the list, in Live's order
    size_t friendCount = 0;
    live_friends::TitleNames titleNames;     // the titles the friends were seen in, named once for the dialog's life
    live_friends::Focus focus;               // the highlight
    int passcodeInputs = 0;                  // the pass code's inputs taken so far, while it is entered
};

// One direction's transfers as the screen shows them.
struct TransferView {
    int running;            // 0: nothing moves this way
    double bytesPerSecond;  // averaged over the last seconds
    int64_t done;           // of the transfers whose size is known
    int64_t total;
    std::string name;       // the newest transfer's file
};

// What the main thread decides the screen shows; the rest (the log, the network, the clients, the console) is read
// from where it is kept.
struct View {
    Tab tab = Tab::TITLES;
    titles::TitleList titleList;        // the title folders' titles and subfolders, as far as they were read
    std::set<std::string> openFolders;  // the TITLES tab's open folders (TitleNode keys)
    uint32_t treeRevision = 0;          // counts the changes to titleList and openFolders: the tree is made again after one
    std::string selectedNode;           // the TITLES tab's selected node (its key), the first when none
    int deleteTitle = -1;               // the title (in titles) whose folder the delete box is about
    std::string deleteFolder;           // that folder's path: the question stays about it when the list is read again
    AddressEditor address;
    live_profiles::Pane livePane = live_profiles::Pane::SERVICE;  // the XBOX LIVE tab's panel that has the focus
    int liveSelected = 0;                          // the highlighted row of the services panel, whose profiles are listed
    live_profiles::Selection liveProfile;          // the profiles panel's highlight: a row of the list, or an action under it
    std::vector<live_profiles::Profile> profiles;  // the console's stored users, read as the tab opens and after a delete
    uint32_t profilesRevision = 0;                 // counts the readings of profiles: their rows' text is made again after one
    size_t logScroll = 0;  // log lines scrolled back from the newest
    int extensionSelected = 0;  // the selected row of the EXTENSIONS tab (one past the list: its buttons)
    int extensionColumn = FIRST_COLUMN;  // ON or OFF on an extension's row, APPLY or RESET on the buttons
    std::map<std::string, bool> extensionChoices;  // by name, the extensions whose radio buttons were changed: on or off
    int exitSelected = 0;       // the selected button of the EXIT tab (an index into ListExitActions)
    bool bootManager = false;   // OXOS's Boot Manager is on the console: the EXIT tab offers it
    bool titleDisc = false;     // a title's disc is in the drive: START launches it
    bool confirmingDelete = false;  // the TITLES tab asks whether to delete deleteTitle's folder
    std::string question;           // a question answered with A (yes) or B (no) over the tab, empty when none
    bool questionIsNotice = false;  // the question is a notice: A or B closes it
    bool questionIsWait = false;    // the question is a wait the dash ends itself: no buttons
    bool questionIsWarning = false; // the question is a warning: drawn as one, with questionAlert
    std::string questionDetail;     // lines under it in small text ("\n" between them), empty when none
    std::string questionAlert;      // a line under those in the dialog's colour, empty when none
    bool questionKeepsCase = false; // questionDetail is drawn as written (an e-mail address), not in capitals
    std::string questionAlternative;  // a third answer on X ("NO"): B's is then CANCEL; empty when there is none
    bool questionCancellable = false; // a wait that B cancels
    TextEntry entry;                // a text typed on the modal keyboard over the tab (a new profile's gamertag)
    FormPage page;                  // a page of fields under that keyboard (ADD's and RECOVER's)
    ProfileDialog profileDialog;    // a profile's facts and friends over the screen, under the keyboard and the questions
    std::string deleteRefusal;      // why it cannot be deleted (the dash runs from it), empty when it can
    bool launching = false;
    std::string message;   // what is starting, while launching
    TransferView upload{};
    TransferView download{};
};

// Sets the video mode (720p when offered, else 640 x 480), starts the GPU and makes the logo. False when the screen
// cannot be shown (the debug output says why).
[[nodiscard]] bool Open();

// Destroys what Open made and stops the GPU, before a launch.
void Close();

[[nodiscard]] bool IsOpen();

// How many lines the ACTIVITY LOG tab shows, for scrolling by a page.
[[nodiscard]] size_t GetLogLinesShown();

// The TITLES tab's tree as it shows now: each title folder, under an open one its subfolders, its titles' folders and
// its own XBEs, under an open subfolder the same again, under an open title's folder its XBEs.
enum class TitleNodeKind : uint8_t {
    TITLE_FOLDER,  // a title folder of xodk_dash.ini, "F:\Games"
    SUBFOLDER,     // a folder in it with no XBE of its own, "F:\Games\Racing"
    FOLDER,        // a title's folder, "F:\Games\Some Title"
    XBE,           // an XBE in that, or directly in a title folder or a subfolder
};

struct TitleNode {
    TitleNodeKind kind;
    int depth;          // 0 for a title folder
    std::string key;    // TitleNodeKey: the same node after the list is read again
    std::string label;  // a title folder's path (titles::FormatTitleFolder), a folder's name, an XBE's file name
    int title;          // the XBE (in View::titleList); for a title's folder its first XBE; -1 for the other folders
    bool open;          // a folder showing what is in it
    bool deploy;        // the deploy folder, or in it
    bool deletable;     // B deletes its title's folder (titles::CheckDelete): a title's folder under the deploy folder, or an XBE in one
    bool unavailable;   // a title folder that could not be listed: it does not open
    int count;          // a title folder's titles, a folder's XBEs
    std::string path;   // a folder's or an XBE's path as the console spells it
    std::string location;  // the title folder it is under (its own path for a title folder)
};

[[nodiscard]] std::vector<TitleNode> ListTitleNodes(const View &view);

// A TitleNode's key: a title folder's is its path in lower case; a node under one adds '>' and its path from there
// ("e:\\games>racing\\kart"), so a folder under two title folders (E:\\ and E:\\Games) is two nodes.
[[nodiscard]] std::string TitleNodeKey(const std::string &location, const std::string &path = {});

// An address row's name ("DNS 1", "DEBUGGER ADDRESS"), as the keyboard's title while the row is typed; empty for the
// other rows.
[[nodiscard]] const char *GetAddressRowLabel(int row);

// Whether row is shown on the IP ADDRESS tab, and whether it can be selected (an address only while its mode is STATIC).
[[nodiscard]] bool IsAddressRowShown(const AddressEditor &editor, int row);
[[nodiscard]] bool IsAddressRowSelectable(const AddressEditor &editor, int row);

// The XBOX LIVE tab's rows: Default, then xodk_dash.ini's services or the built-in ones.
[[nodiscard]] std::vector<live_services::Service> ListLiveServices();

// Whether the XBOX LIVE tab can be used now, by the network's state as the console card shows it, and why not. Cheap:
// asked every frame.
[[nodiscard]] live_profiles::Availability GetLiveAvailability();

// The details dialog's lines for the service on row (live_services::DescribeDetails).
[[nodiscard]] std::string DescribeLiveService(const AddressEditor &editor, int row);

// The row of the active service: the one the saved DNS servers are, or -1 when they are no service's.
[[nodiscard]] int FindActiveLiveService(const AddressEditor &editor);

// The name of the Live service whose first DNS server is values' DNS 1, or empty: for no service's, and while the DNS
// servers are the network's own.
[[nodiscard]] std::string FindDnsServiceName(const address_settings::Editable &values);

// values' DNS servers as the Live services' rules take them, and setting written into the editor's values (the saved
// servers put back when it is the network's own, so going back to the saved choice leaves no change pending).
[[nodiscard]] live_services::DnsSetting GetDnsSetting(const address_settings::Editable &values);
void SetDnsSetting(AddressEditor &editor, const live_services::DnsSetting &setting);

// Whether extension is to be on: as its radio buttons were set, else as oxos_extensions.ini has it.
[[nodiscard]] bool IsWantedOn(const View &view, const extensions::Extension &extension);

// Whether any extension's radio buttons differ from oxos_extensions.ini.
[[nodiscard]] bool HasExtensionChanges(const View &view, const std::vector<extensions::Extension> &list);

// The EXIT tab's buttons, in order.
[[nodiscard]] std::vector<ExitAction> ListExitActions(const View &view);

// Draws view (animated: call it every frame) and shows it at the next vertical blank.
void Draw(const View &view);

}  // namespace dash::screen
