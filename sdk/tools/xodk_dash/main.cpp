// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK Dash: the debug dashboard of an OXOS development console. Its services: the titles in the title folders
// (xodk_dash.ini), the development builds XODK's deploy tool puts in the deploy folder newest first, started with the
// pad; the console's drives over FTP (any client, any login), with SITE LAUNCH for deploy tools and SITE TITLES for
// their lists; the console's network settings, edited with the pad; the network, the debugger, the kernel, the free
// space, the transfers and the activity on screen; and the discovery answer deploy tools find the console by (UDP 2161).
// OXOS installs it as C:\OXOS\apps\xodk_dash.xbe; it also runs as a plain title on stock kernels.
//
// The main thread owns the screen and the controllers and starts titles (ftp_server.cpp asks it to); the FTP server
// runs on threads of its own. A launch stops the server and the network, the screen (with it the GPU) and the USB host
// first, so the next title finds the network card, the GPU and the USB controllers stopped.
//
// Pad: LT and RT switch tabs (TITLES, XBOX LIVE, IP ADDRESS, EXTENSIONS, ACTIVITY LOG, EXIT); the D-pad moves within a tab (held
// up or down, it repeats; left and right pick between two choices or buttons, and on XBOX LIVE go between its services
// and the highlighted service's profiles, where A on a profile opens its dialog: its facts and DELETE, and its friends
// with a sign-in held while the dialog is open); A selects (on IP ADDRESS and EXTENSIONS
// it picks the highlighted choice, and APPLY saves the changes: on EXTENSIONS the dash then starts again so the kernel
// loads or leaves the extensions); B deletes the selected development build (after asking: A yes, B no) and cancels an
// address being edited; BACK reboots the console at once.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <span>
#include <strings.h>
#include <sys/stat.h>
#include <thread>
#include <xodk.hpp>
#include "activity.hpp"
#include "address_settings.hpp"
#include "console_status.hpp"
#include "dash_settings.hpp"
#include "file_system.hpp"
#include "ftp_server.hpp"
#include "live_friends.hpp"
#include "live_profiles.hpp"
#include "live_registration.hpp"
#include "profile_creation.hpp"
#include "profile_recovery.hpp"
#include "screen.hpp"
#include "extension_settings.hpp"
#include "titles.hpp"

using namespace dash;

namespace {

constexpr uint64_t SPEED_INTERVAL_MS = 1000;
constexpr int ROWS_PER_JUMP = 5;
constexpr uint64_t STARTING_ANIMATION_MS = 700;
constexpr uint64_t RESCAN_DELAY_MS = 1500;
constexpr uint64_t BUSY_FRAME_MS = 100;

namespace gamepad = xodk::input::gamepad;
namespace ui = xodk::ui;
using gamepad::Button;

// Milliseconds since the dash started.
uint64_t Ticks()
{
    static const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
}

// What a failed launch leaves in the launch data when the dash starts itself again, so it can say what failed.
constexpr char FAILED_LAUNCH_MARK[16] = "XODK Dash!";

struct FailedLaunchNote {
    char mark[sizeof(FAILED_LAUNCH_MARK)];
    char path[260];
};
static_assert(sizeof(FailedLaunchNote) <= xodk::title::LAUNCH_DATA_BYTES);

// --- Starting titles

// Stops what the dash runs (the FTP server and the network, the screen and the GPU, the USB host), so the next title
// starts on stopped hardware.
void StopEverything()
{
    ftp::Stop();
    screen::Close();
    gamepad::Stop();
}

// Plays the starting animation for name and stops the FTP server and the pads, before a launch. The screen stays up:
// the GPU's shutdown at the reboot leaves its last frame on screen for the title, to start from or play a transition
// from (video::TakePreviousTitleFrame).
void PrepareLaunch(screen::View &view, const std::string &path, const std::string &name)
{
    view.launching = true;
    view.message = "Starting " + name;
    for (uint64_t start = Ticks(); Ticks() - start < STARTING_ANIMATION_MS;)
        screen::Draw(view);
    Log(LogKind::INFO, "starting %s", path.c_str());
    ftp::Stop();
    gamepad::Stop();
}

// Starts the title at path, with a way back to the dash when returnHere (ReturnToCaller). When the title cannot start,
// the dash starts itself again with a note saying so (or, after a format, reboots).
[[noreturn]] void Launch(screen::View &view, const std::string &path, const std::string &name, bool rebootOnFailure, bool returnHere = false)
{
    PrepareLaunch(view, path, name);
    bool started = returnHere ? xodk::title::LaunchTitleAndReturn(path.c_str(), nullptr) : xodk::title::LaunchTitle(path.c_str(), nullptr);
    if (started || rebootOnFailure)
        xodk::title::Reboot();
    std::array<uint8_t, xodk::title::LAUNCH_DATA_BYTES> data{};
    FailedLaunchNote note{};
    std::memcpy(note.mark, FAILED_LAUNCH_MARK, sizeof(FAILED_LAUNCH_MARK));
    std::snprintf(note.path, sizeof(note.path), "%s", path.c_str());
    std::memcpy(data.data(), &note, sizeof(note));
    char self[260];
    if (xodk::title::GetImagePath(self, sizeof(self)))
        static_cast<void>(xodk::title::LaunchTitle(self, data.data()));
    xodk::title::Reboot();
}

// Starts the dash again (a quick reboot): the kernel loads the extensions oxos_extensions.ini turns on before each title,
// and extensions read their settings as they load, so a change to either takes effect this way. Reboots when the dash
// cannot find its own XBE.
[[noreturn]] void RestartDash(screen::View &view, const char *why)
{
    Log(LogKind::INFO, "starting XODK Dash again: %s", why);
    char self[260];
    if (!xodk::title::GetImagePath(self, sizeof(self))) {
        StopEverything();
        xodk::title::Reboot();
    }
    Launch(view, self, "XODK Dash", true);
}

[[noreturn]] void GoToDashboard()
{
    Log(LogKind::INFO, "going to the dashboard");
    StopEverything();
    xodk::title::LaunchDashboard(xodk::title::DashboardPage::MAIN);
}

// Logs the launch that failed before this start, when the dash started itself again after it.
void ReportFailedLaunch()
{
    const uint8_t *data = nullptr;
    if (xodk::title::GetLaunchData(&data) != xodk::title::LaunchKind::BY_TITLE || data == nullptr)
        return;
    FailedLaunchNote note{};
    std::memcpy(&note, data, sizeof(note));
    if (std::memcmp(note.mark, FAILED_LAUNCH_MARK, sizeof(FAILED_LAUNCH_MARK)) != 0)
        return;
    note.path[sizeof(note.path) - 1] = '\0';
    Log(LogKind::FAILURE, "launch FAILED: %s", note.path);
}

// Carries out what a client asked for.
void CarryOut(screen::View &view, const Request &request)
{
    if (request.kind == RequestKind::DASHBOARD)
        GoToDashboard();
    Launch(view, request.path, titles::ReadTitleName(request.path), request.rebootOnFailure);
}

// --- The pad

// One step of the profile dialog's sign-in (further down), which every loop that draws while the dialog is open takes
// each frame: a question, a notice and the keyboard over the dialog keep its connection to the service alive.
void StepProfileDialog(screen::View &view);

// Asks question (with detail under it in small text, when given) over the tab until A (yes, true) or B (no) is pressed;
// meanwhile the screen goes on drawing.
bool Confirm(screen::View &view, const std::string &question, const std::string &detail = {})
{
    view.question = question;
    view.questionDetail = detail;
    for (;;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (!event.pressed || (event.button != Button::A && event.button != Button::B))
                continue;
            view.question.clear();
            view.questionDetail.clear();
            return event.button == Button::A;
        }
        StepProfileDialog(view);
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// Asks question as a warning, with detail under it and alert under that in the warning's colour: A (yes, true) or B.
bool ConfirmWarning(screen::View &view, const std::string &question, const std::string &detail, const std::string &alert)
{
    view.questionIsWarning = true;
    view.questionAlert = alert;
    bool confirmed = Confirm(view, question, detail);
    view.questionIsWarning = false;
    view.questionAlert.clear();
    return confirmed;
}

// Shows text (with detail under it) over the tab until A or B closes it.
void Notify(screen::View &view, const std::string &text, const std::string &detail = {})
{
    view.questionIsNotice = true;
    static_cast<void>(Confirm(view, text, detail));
    view.questionIsNotice = false;
}

// What is typed on the modal keyboard, and how.
struct TextPrompt {
    const char *title;              // over the keyboard's preview
    ui::KeyboardLayout layout;
    bool capitals = false;          // the layout opens shifted
    size_t maximumLength = 0;       // in characters; 0: no limit
    const char *pattern = nullptr;  // an input pattern (ui.hpp) in place of the layout's own; null for the layout's
};

// Types a text on the modal keyboard as prompt says, into text, which starts as it is (in the pattern's form when
// there is one); meanwhile the screen goes on drawing. True when it was entered (the enter key or START), false when
// it was left (B or BACK); text has what was typed either way.
bool TypeText(screen::View &view, const TextPrompt &prompt, std::string &text)
{
    screen::TextEntry &entry = view.entry;
    ui::OpenKeyboard(entry.keyboard, prompt.layout, prompt.capitals);
    // B leaves the entry as it leaves everything else on the dash; the keyboard's DEL key deletes.
    entry.keyboard.cancelWithB = true;
    entry.keyboard.title = prompt.title;
    if (prompt.pattern != nullptr) {
        entry.keyboard.pattern = prompt.pattern;
        entry.keyboard.patternShortGroups = false;
        text = ui::FormatPatternText(prompt.pattern, false, text);
    }
    entry.box = ui::TextBoxState{text, text.size(), prompt.maximumLength};
    entry.open = true;
    for (;;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (!event.pressed)
                continue;
            ui::KeyboardResult result = ui::PressKeyboard(entry.keyboard, entry.box, event.button);
            if (result == ui::KeyboardResult::NONE)
                continue;
            text = entry.box.text;
            entry.open = false;
            return result == ui::KeyboardResult::ENTER;
        }
        StepProfileDialog(view);
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// The index of the selected node in nodes, 0 when it is not there.
size_t FindSelectedNode(const screen::View &view, const std::vector<screen::TitleNode> &nodes)
{
    for (size_t index = 0; index < nodes.size(); index++) {
        if (nodes[index].key == view.selectedNode)
            return index;
    }
    return 0;
}

// Reads the title folders (and their open subfolders) again and gives the list to the FTP server (SITE TITLES). The
// selected node stays selected where it is still there, else the folder it was in; a delete question stays about its
// folder, and closes when the folder is gone.
void RefreshTitles(screen::View &view)
{
    view.titleList = titles::FindTitles([&view](const std::string &location, const std::string &path) {
        return view.openFolders.contains(screen::TitleNodeKey(location, path));
    });
    view.treeRevision++;
    titles::Publish(view.titleList);
    if (view.confirmingDelete) {
        view.deleteTitle = -1;
        for (size_t index = 0; index < view.titleList.titles.size() && view.deleteTitle < 0; index++) {
            if (titles::GetOwnFolder(view.titleList.titles[index]) == view.deleteFolder)
                view.deleteTitle = static_cast<int>(index);
        }
        view.confirmingDelete = view.deleteTitle >= 0;
    }
    std::vector<screen::TitleNode> nodes = screen::ListTitleNodes(view);
    auto shown = [&nodes](const std::string &key) {
        for (const screen::TitleNode &node : nodes) {
            if (node.key == key)
                return true;
        }
        return false;
    };
    std::string key = view.selectedNode;
    while (!key.empty() && !shown(key)) {
        size_t separator = key.find_last_of("\\>");
        key = separator == std::string::npos ? "" : key.substr(0, separator);
    }
    view.selectedNode = key.empty() && !nodes.empty() ? nodes.front().key : key;
}

// A drive path ("E:\\XODK-DEV\\demo") or a kernel path through a drive ("\\??\\E:\\XODK-DEV\\demo") as the kernel path of
// its device ("\\Device\\Harddisk0\\Partition1\\XODK-DEV\\demo"), without a closing backslash; empty when a drive in it
// is not mapped.
std::string ResolveDrivePath(std::string path)
{
    // A drive's link may point at another drive's path: a few steps at most.
    for (int step = 0; step < 4; step++) {
        size_t drive = 0;
        if (path.rfind("\\??\\", 0) == 0)
            drive = 4;
        if (path.size() < drive + 2 || path[drive + 1] != ':')
            break;
        std::string target = xodk::console::storage::GetDriveTarget(path[drive]);
        if (target.empty())
            return {};
        path = target + "\\" + path.substr(drive + 2);
    }
    std::string resolved;
    for (char character : path) {
        if (character == '\0' || (character == '\\' && !resolved.empty() && resolved.back() == '\\'))
            continue;
        resolved += character;
    }
    while (!resolved.empty() && resolved.back() == '\\')
        resolved.pop_back();
    return resolved;
}

// Whether folder (a drive path) is the folder the dash itself runs from, D: (deleting it would pull the dash's own
// files from under it).
bool IsOwnFolder(const std::string &folder)
{
    std::string own = ResolveDrivePath("D:\\");
    std::string resolved = ResolveDrivePath(folder);
    return !own.empty() && resolved.size() == own.size() && strncasecmp(resolved.c_str(), own.c_str(), own.size()) == 0;
}

// B on a development build: ask first (or say why it cannot be deleted). Only a title's own folder under the deploy
// folder is ever deleted (titles::CheckDelete): the tree offers B nowhere else, and a title that got here another way is
// refused in words.
void AskToDelete(screen::View &view, int title)
{
    const titles::InstalledTitle &build = view.titleList.titles[static_cast<size_t>(title)];
    titles::DeleteAnswer answer = titles::CheckDelete(build, settings::Get().titleFolders);
    if (answer != titles::DeleteAnswer::FOLDER) {
        Notify(view, titles::DescribeDeleteAnswer(answer), build.path);
        return;
    }
    view.deleteTitle = title;
    view.deleteFolder = titles::GetOwnFolder(build);
    view.confirmingDelete = true;
    view.deleteRefusal = IsOwnFolder(view.deleteFolder) ? "THE DASH RUNS FROM THIS FOLDER" : "";
}

// A in the question: deletes the build's whole folder, then reads the list again.
void DeleteSelectedBuild(screen::View &view)
{
    const titles::InstalledTitle title = view.titleList.titles[static_cast<size_t>(view.deleteTitle)];
    view.confirmingDelete = false;
    // The rule again, on the title as the list has it now: nothing but a title's own folder in the deploy folder goes.
    titles::DeleteAnswer answer = titles::CheckDelete(title, settings::Get().titleFolders);
    std::string folder = titles::GetOwnFolder(title);
    if (answer != titles::DeleteAnswer::FOLDER || folder != view.deleteFolder || IsOwnFolder(folder)) {
        Log(LogKind::FAILURE, "delete %s refused", title.path.c_str());
        return;
    }
    std::error_code error = file_system::DeleteTree(file_system::SplitDrivePath(folder));
    if (error)
        Log(LogKind::FAILURE, "delete %s FAILED: %s", folder.c_str(), file_system::DescribeError(error).c_str());
    else
        Log(LogKind::SUCCESS, "deleted %s (%s)", folder.c_str(), title.name.c_str());
    RefreshTitles(view);
}

// Opens a folder node of the tree; a subfolder's contents are read the first time it opens.
void OpenFolder(screen::View &view, const screen::TitleNode &node)
{
    view.openFolders.insert(node.key);
    view.treeRevision++;
    if (node.kind != screen::TitleNodeKind::SUBFOLDER || titles::IsListed(view.titleList, node.location, node.path))
        return;
    for (const titles::Subfolder &subfolder : view.titleList.subfolders) {
        if (subfolder.path == node.path && subfolder.location == node.location) {
            titles::ListFolder(subfolder.path, subfolder.location, subfolder.inDeployFolder, &view.titleList);
            break;
        }
    }
    titles::Publish(view.titleList);
}

void PressOnTitles(screen::View &view, Button button)
{
    if (view.confirmingDelete) {
        if (button == Button::A && view.deleteRefusal.empty())
            DeleteSelectedBuild(view);
        else if (button == Button::B)
            view.confirmingDelete = false;
        return;
    }
    // The tree: up and down move, right opens a folder (or goes into an open one), left closes it (or goes up to the
    // folder it is in), A opens or closes a folder and launches an XBE after asking, B deletes a development build. A
    // title folder that cannot be listed only lets the selection pass.
    std::vector<screen::TitleNode> nodes = screen::ListTitleNodes(view);
    if (nodes.empty())
        return;
    size_t index = FindSelectedNode(view, nodes);
    const screen::TitleNode node = nodes[index];
    bool folder = node.kind != screen::TitleNodeKind::XBE;
    if (button == Button::DPAD_UP) {
        index = index > 0 ? index - 1 : 0;
    } else if (button == Button::DPAD_DOWN) {
        index = std::min(nodes.size() - 1, index + 1);
    } else if (node.unavailable) {
        return;
    } else if (button == Button::DPAD_RIGHT && folder && !node.open) {
        OpenFolder(view, node);
    } else if (button == Button::DPAD_RIGHT && folder) {
        index = index + 1 < nodes.size() && nodes[index + 1].depth > node.depth ? index + 1 : index;
    } else if (button == Button::DPAD_LEFT && folder && node.open) {
        view.openFolders.erase(node.key);
        view.treeRevision++;
    } else if (button == Button::DPAD_LEFT) {
        while (index > 0 && nodes[index].depth >= node.depth)
            index--;
    } else if (button == Button::A && folder) {
        if (node.open) {
            view.openFolders.erase(node.key);
            view.treeRevision++;
        } else {
            OpenFolder(view, node);
        }
    } else if (button == Button::A) {
        // A copy: the list may be read again while the question is up.
        const titles::InstalledTitle title = view.titleList.titles[static_cast<size_t>(node.title)];
        if (Confirm(view, "Launch " + title.name + "?", title.path))
            Launch(view, title.path, title.name, false);
    } else if (button == Button::B && node.deletable) {
        // Only a development build's folder is deleted here: a title in another title folder is the user's own, and an
        // XBE directly in a title folder has no folder of its own to delete.
        AskToDelete(view, node.title);
    }
    view.selectedNode = nodes[index].key;
}

// What APPLY asks before XODK Dash starts again (the debugger and the kernel's extensions take new settings at a launch).
constexpr const char *RESTART_QUESTION = "Restart XODK Dash?";
constexpr const char *RESTART_DETAIL = "XODK Dash needs to restart to apply new settings.";

// The DNS servers of values for a log line: "DNS 192.0.2.10, 192.0.2.11", with the name IP ADDRESS shows beside DNS 1
// when it is a Live service's ("DNS 192.0.2.10 (My Service), 192.0.2.11"), or "DNS from the network".
std::string DescribeDns(const address_settings::Editable &values)
{
    if (!values.manualDns)
        return "DNS from the network";
    std::string name = screen::FindDnsServiceName(values);
    return "DNS " + xodk::network::FormatAddress(values.addresses[static_cast<size_t>(address_settings::Address::PRIMARY_DNS)])
           + (name.empty() ? "" : " (" + name + ")") + ", "
           + xodk::network::FormatAddress(values.addresses[static_cast<size_t>(address_settings::Address::SECONDARY_DNS)]);
}

// Logs which Xbox Live service the saved DNS servers are: at the start and after each save of the console's settings.
void LogLiveService(const address_settings::Editable &saved)
{
    const std::vector<live_services::Service> services = screen::ListLiveServices();
    int row = live_services::FindService(services, screen::GetDnsSetting(saved), saved.manual);
    if (row >= 0)
        Log(LogKind::INFO, "Xbox Live service: %s", services[static_cast<size_t>(row)].label.c_str());
    else
        Log(LogKind::INFO, "Xbox Live service: none (%s)", saved.manualDns ? "custom DNS servers" : "a static address without DNS servers");
}

// After the console's DNS servers were saved: when they are other servers than before, the console's next sign-in is
// with another Xbox Live service, and the sign-in tickets kept on the hard disk, which name the old service's gateway
// (sdk/docs/live.md, "Which service"), are cleared. A failure is logged and the switch stands.
void ClearTicketsAfterSwitch(const address_settings::Editable &before, const address_settings::Editable &after)
{
    if (!live_services::IsServiceChange(screen::GetDnsSetting(before), screen::GetDnsSetting(after)))
        return;
    xodk::live::Result cleared = xodk::live::ClearKeptTickets();
    if (cleared == xodk::live::Result::SUCCESS)
        Log(LogKind::SUCCESS, "kept sign-in tickets cleared");
    else
        Log(LogKind::WARNING, "kept sign-in tickets not cleared: %s", xodk::live::DescribeResult(cleared));
}

// APPLY: saves what changed: the console's settings (then the network starts again with them) and the debugger's
// (offering to start the dash again so the debugger takes them). A problem is shown and nothing more is saved.
void Apply(screen::View &view)
{
    screen::AddressEditor &editor = view.address;
    const auto &addresses = editor.values.addresses;
    bool consoleChanged = editor.values != editor.saved;
    bool debuggerChanged = editor.debugger != editor.savedDebugger;
    std::string problem;
    if (debuggerChanged && editor.debugger.manual && editor.values.manual && editor.debugger.address == addresses[0])
        problem = "The debugger needs an address of its own.";
    if (problem.empty() && consoleChanged)
        problem = address_settings::Save(editor.values);
    if (problem.empty() && debuggerChanged)
        problem = address_settings::SaveDebugger(editor.debugger);
    if (!problem.empty()) {
        Log(LogKind::FAILURE, "network settings: %s", problem.c_str());
        Notify(view, "Not saved", problem);
        return;
    }
    if (consoleChanged) {
        if (editor.values.manual)
            Log(LogKind::SUCCESS, "network settings saved: static %s, mask %s, gateway %s, %s", xodk::network::FormatAddress(addresses[0]).c_str(),
                xodk::network::FormatAddress(addresses[1]).c_str(), xodk::network::FormatAddress(addresses[2]).c_str(),
                DescribeDns(editor.values).c_str());
        else
            Log(LogKind::SUCCESS, "network settings saved: DHCP, %s", DescribeDns(editor.values).c_str());
        ClearTicketsAfterSwitch(editor.saved, editor.values);
        editor.saved = editor.values;
        LogLiveService(editor.saved);
        ftp::Restart();
    }
    editor.row = screen::BUTTONS_ROW;
    editor.column = screen::FIRST_COLUMN;
    if (!debuggerChanged)
        return;
    Log(LogKind::SUCCESS, "debugger address saved: %s",
        editor.debugger.manual ? xodk::network::FormatAddress(editor.debugger.address).c_str() : "DHCP");
    editor.savedDebugger = editor.debugger;
    if (Confirm(view, RESTART_QUESTION, RESTART_DETAIL))
        RestartDash(view, "the debugger's address changed");
}

// The address on an address row.
xodk::network::Ipv4Address &AddressOnRow(screen::AddressEditor &editor)
{
    if (editor.row == screen::DEBUGGER_ADDRESS_ROW)
        return editor.debugger.address;
    return editor.values.addresses[static_cast<size_t>(editor.row - screen::FIRST_ADDRESS_ROW)];
}

// An address row being edited: typed in its text box on the IPv4 keyboard. Enter keeps the address when it is one
// (else the box stays open and says so); B or BACK leaves it as it was.
void PressWhileEditing(screen::AddressEditor &editor, Button button)
{
    ui::KeyboardResult result = ui::PressKeyboard(editor.keyboard, editor.box, button);
    if (result == ui::KeyboardResult::CANCEL) {
        editor.editing = false;
        return;
    }
    if (result != ui::KeyboardResult::ENTER)
        return;
    std::optional<xodk::network::Ipv4Address> typed = xodk::network::ParseAddress(editor.box.text);
    if (!typed) {
        ui::ShowToast(editor.toast, "NOT AN IP ADDRESS");
        return;
    }
    AddressOnRow(editor) = *typed;
    // A DNS server typed here is the console's from now on, also where the servers were the network's own.
    bool console = editor.row != screen::DEBUGGER_ADDRESS_ROW;
    if (console && address_settings::IsDnsServer(static_cast<address_settings::Address>(editor.row - screen::FIRST_ADDRESS_ROW)))
        editor.values.manualDns = true;
    editor.editing = false;
}

// Opens the selected address row's text box with its address, on the IPv4 keyboard.
void StartEditing(screen::AddressEditor &editor)
{
    editor.editing = true;
    editor.box = ui::TextBoxState{xodk::network::FormatAddress(AddressOnRow(editor)), 0, 15};
    editor.box.caret = editor.box.text.size();
    ui::OpenKeyboard(editor.keyboard, ui::KeyboardLayout::IPV4);
    // B leaves the entry as it leaves everything else on the dash; the keypad's DEL key deletes.
    editor.keyboard.cancelWithB = true;
    editor.keyboard.title = screen::GetAddressRowLabel(editor.row);
}

bool IsModeRow(int row)
{
    return row == screen::MODE_ROW || row == screen::DEBUGGER_MODE_ROW;
}

// Selects row, highlighting its current mode on a mode row and the first button on the buttons row.
void SelectRow(screen::AddressEditor &editor, int row)
{
    editor.row = row;
    editor.column = screen::FIRST_COLUMN;
    bool manual = row == screen::DEBUGGER_MODE_ROW ? editor.debugger.manual : editor.values.manual;
    if (IsModeRow(row) && manual)
        editor.column = screen::SECOND_COLUMN;
}

// The next row up (step -1) or down (+1) that can be selected, or row itself at the end.
int MoveRow(const screen::AddressEditor &editor, int row, int step)
{
    for (int next = row + step; next >= 0 && next < screen::ADDRESS_ROW_COUNT; next += step) {
        if (screen::IsAddressRowSelectable(editor, next))
            return next;
    }
    return row;
}

// The buttons: APPLY or RESET while changes are pending, else RESTART NETWORK (the network starts again with the saved
// settings).
void PressOnButtons(screen::View &view)
{
    screen::AddressEditor &editor = view.address;
    if (!screen::IsChanged(editor)) {
        Log(LogKind::INFO, "restarting the network");
        ftp::Restart();
    } else if (editor.column == screen::FIRST_COLUMN) {
        Apply(view);
    } else {
        editor.values = editor.saved;
        editor.debugger = editor.savedDebugger;
        editor.column = screen::FIRST_COLUMN;
    }
}

void PressOnAddress(screen::View &view, Button button)
{
    screen::AddressEditor &editor = view.address;
    if (editor.editing) {
        PressWhileEditing(editor, button);
        return;
    }
    bool twoColumns = IsModeRow(editor.row) || (editor.row == screen::BUTTONS_ROW && screen::IsChanged(editor));
    if (button == Button::DPAD_UP) {
        SelectRow(editor, MoveRow(editor, editor.row, -1));
    } else if (button == Button::DPAD_DOWN) {
        SelectRow(editor, MoveRow(editor, editor.row, 1));
    } else if (button == Button::DPAD_LEFT && twoColumns) {
        editor.column = screen::FIRST_COLUMN;
    } else if (button == Button::DPAD_RIGHT && twoColumns) {
        editor.column = screen::SECOND_COLUMN;
    } else if (button == Button::A && IsModeRow(editor.row)) {
        bool manual = editor.column == screen::SECOND_COLUMN;
        if (editor.row == screen::DEBUGGER_MODE_ROW) {
            editor.debugger.manual = manual;
        } else if (manual != editor.values.manual) {
            // A fixed address has its DNS servers set by hand too. Back on DHCP they are as saved for DHCP (a Live
            // service's stay), or the network's own when the saved address is fixed.
            editor.values.manual = manual;
            editor.values.manualDns = manual || (!editor.saved.manual && editor.saved.manualDns);
        }
    } else if (button == Button::A && editor.row == screen::BUTTONS_ROW) {
        PressOnButtons(view);
    } else if (button == Button::A) {
        StartEditing(editor);
    }
}

// Shows the IP ADDRESS tab's debugger rows while oxos_gdb is installed (moving the selection off them otherwise).
void ShowDebuggerRows(screen::AddressEditor &editor)
{
    editor.showDebugger = console_status::GetDebuggerState() != console_status::DebuggerState::NONE;
    if (!screen::IsAddressRowShown(editor, editor.row))
        SelectRow(editor, screen::BUTTONS_ROW);
}

// The IP ADDRESS tab's settings read again (unless changes are pending), with whether the debugger's rows show.
void LoadAddresses(screen::AddressEditor &editor)
{
    ShowDebuggerRows(editor);
    if (screen::IsChanged(editor))
        return;
    editor.saved = address_settings::Load();
    editor.values = editor.saved;
    editor.savedDebugger = address_settings::LoadDebugger();
    editor.debugger = editor.savedDebugger;
    if (!screen::IsAddressRowSelectable(editor, editor.row))
        SelectRow(editor, screen::MODE_ROW);
}

// A service enabled on XBOX LIVE: saves the chosen DNS servers into the console's settings, as IP ADDRESS's APPLY does (the rest
// of the settings as saved, so an address being edited on IP ADDRESS stays pending), reads them back, clears the kept
// sign-in tickets when the servers are others than before, and starts the network again with them.
void ApplyLiveService(screen::View &view)
{
    constexpr size_t PRIMARY = static_cast<size_t>(address_settings::Address::PRIMARY_DNS);
    constexpr size_t SECONDARY = static_cast<size_t>(address_settings::Address::SECONDARY_DNS);
    screen::AddressEditor &editor = view.address;
    address_settings::Editable wanted = editor.saved;
    wanted.manualDns = editor.values.manualDns;
    wanted.addresses[PRIMARY] = editor.values.addresses[PRIMARY];
    wanted.addresses[SECONDARY] = editor.values.addresses[SECONDARY];
    std::string problem = address_settings::Save(wanted);
    if (!problem.empty()) {
        Log(LogKind::FAILURE, "network settings: %s", problem.c_str());
        Notify(view, "Not saved", problem);
        return;
    }
    // What the log and the tabs show from here on is what the disk holds now.
    const address_settings::Editable stored = address_settings::Load();
    ClearTicketsAfterSwitch(editor.saved, stored);
    editor.saved.manualDns = stored.manualDns;
    editor.saved.addresses[PRIMARY] = stored.addresses[PRIMARY];
    editor.saved.addresses[SECONDARY] = stored.addresses[SECONDARY];
    screen::SetDnsSetting(editor, screen::GetDnsSetting(editor.saved));
    Log(LogKind::SUCCESS, "network settings saved: %s", DescribeDns(editor.saved).c_str());
    LogLiveService(editor.saved);
    ftp::Restart();
}

// --- The XBOX LIVE tab

// Reads the console's stored users, in the order the console lists them, with each one's details: as the tab opens
// and after a delete, never each frame (it reads the disk).
void LoadProfiles(screen::View &view)
{
    std::array<xodk::live::StoredUser, xodk::live::MAX_STORED_USERS> stored{};
    size_t count = xodk::live::GetStoredUsers(stored);
    view.profiles.clear();
    for (size_t index = 0; index < count; index++) {
        live_profiles::Profile profile;
        profile.id = stored[index].id;
        profile.gamertag = stored[index].gamertag.data();
        profile.requiresPasscode = stored[index].requiresPasscode;
        xodk::live::StoredUserDetails details{};
        if (xodk::live::GetStoredUserDetails(stored[index].id, &details) == xodk::live::Result::SUCCESS) {
            profile.verified = true;
            profile.domain = details.domain.data();
            profile.realm = details.realm.data();
            profile.slot = details.slot;
            profile.lastSignInTime = details.lastSignInTime;
        }
        view.profiles.push_back(std::move(profile));
    }
    view.profilesRevision++;
}

// The tab as it opens: the settings and the profiles read again, the focus on the services panel and the highlight
// on the active service (the first row when the saved DNS servers are no service's).
void OpenLiveTab(screen::View &view)
{
    LoadProfiles(view);
    view.livePane = live_profiles::Pane::SERVICE;
    view.liveSelected = std::max(0, screen::FindActiveLiveService(view.address));
    view.liveProfile = live_profiles::Selection{};
}

// The profiles the highlighted service lists: their places in View::profiles.
std::vector<int> ListShownProfiles(const screen::View &view, const std::vector<live_services::Service> &services)
{
    return live_profiles::ListServiceProfiles(view.profiles, services, view.liveSelected);
}

// --- ADD: a profile at the active service (profile_creation.hpp)

// What ADD keeps between its steps and from one attempt to the next, so that a person tries again with a corrected
// name or key without typing the rest again.
struct ProfileEntry {
    profile_creation::Path path = profile_creation::Path::REQUEST;
    std::string gamertag;
    std::string key;
    std::string email;
    std::string emailConfirmation;
};

ProfileEntry profileEntry;

// A question with three answers over the tab: A yes, X no, B leaves; meanwhile the screen goes on drawing.
profile_creation::Answer AskYesNoLeave(screen::View &view, const char *question)
{
    view.question = question;
    view.questionAlternative = "NO";
    profile_creation::Answer answer = profile_creation::Answer::BACK;
    for (bool answered = false; !answered;) {
        gamepad::ButtonEvent event;
        while (!answered && gamepad::NextButtonEvent(&event)) {
            if (!event.pressed || (event.button != Button::A && event.button != Button::X && event.button != Button::B))
                continue;
            answer = event.button == Button::A   ? profile_creation::Answer::ACCEPTED
                     : event.button == Button::X ? profile_creation::Answer::DECLINED
                                                 : profile_creation::Answer::BACK;
            answered = true;
        }
        if (answered)
            break;
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    view.question.clear();
    view.questionAlternative.clear();
    return answer;
}

// DO YOU HAVE A REGISTRATION KEY?: the answer chooses ADD's path.
profile_creation::Answer AskRegistrationKey(screen::View &view)
{
    profile_creation::Answer answer = AskYesNoLeave(view, profile_creation::KEY_QUESTION);
    if (answer != profile_creation::Answer::BACK)
        profileEntry.path = profile_creation::ChoosePath(answer);
    return answer;
}

// A text row of a form page: its label, what it holds (which sets its check and its hint), how it is typed, and the
// title's text it shows and changes.
struct PageRow {
    const char *label;
    profile_creation::FieldKind kind;
    TextPrompt prompt;
    std::string *text;
};

// Shows a page of text rows with a button under them (the widgets' modal form page) until the button is pressed
// (true) or B leaves it (false). A on a row types its text on the keyboard, where B leaves the text as it was; the
// keyboard takes any text, and the page says what is wrong with it. The line under the rows and whether the button
// can be pressed follow profile_creation::GetPageState.
bool RunFormPage(screen::View &view, const char *title, std::span<const PageRow> rows, const char *button)
{
    screen::FormPage &page = view.page;
    page.title = title;
    page.boxes.assign(rows.size(), ui::TextBoxState{});
    page.fields.assign(rows.size() + 1, ui::Field{});
    for (size_t index = 0; index < rows.size(); index++) {
        page.fields[index].kind = ui::FieldKind::TEXT;
        page.fields[index].label = rows[index].label;
        page.fields[index].text = &page.boxes[index];
    }
    page.fields.back().kind = ui::FieldKind::BUTTON;
    page.fields.back().label = button;
    ui::FormState form;
    std::vector<profile_creation::FieldText> texts(rows.size());
    auto refresh = [&page, &rows, &form, &texts]() {
        for (size_t index = 0; index < rows.size(); index++) {
            page.boxes[index].text = *rows[index].text;
            texts[index] = profile_creation::FieldText{rows[index].kind, *rows[index].text};
        }
        profile_creation::PageState state = profile_creation::GetPageState(texts, form.selected);
        page.line = state.line;
        page.lineIsHint = state.isHint;
        page.fields.back().usable = state.complete;
        page.selected = form.selected;
    };
    refresh();
    // The selection starts on the first row without a text; with every row filled, on the button when it can be
    // pressed, else on the first row.
    form.selected = page.fields.back().usable ? static_cast<int>(rows.size()) : 0;
    for (size_t index = rows.size(); index-- > 0;) {
        if (rows[index].text->empty())
            form.selected = static_cast<int>(index);
    }
    refresh();
    page.open = true;
    bool pressed = false;
    for (bool open = true; open;) {
        gamepad::ButtonEvent event;
        while (open && gamepad::NextButtonEvent(&event)) {
            if (!event.pressed)
                continue;
            if (event.button == Button::B) {
                open = false;
                break;
            }
            ui::FormPress press = ui::PressForm(page.fields, form, event.button);
            if (press.result == ui::FormResult::ACTIVATED && press.field == static_cast<int>(rows.size())) {
                pressed = true;
                open = false;
                break;
            }
            if (press.result == ui::FormResult::ACTIVATED) {
                const PageRow &row = rows[static_cast<size_t>(press.field)];
                const std::string before = *row.text;
                if (!TypeText(view, row.prompt, *row.text))
                    *row.text = before;
            }
            // The line follows the highlight and what was typed.
            refresh();
        }
        if (!open)
            break;
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    page.open = false;
    return pressed;
}

// The rows ADD's and RECOVER's pages are made of.
PageRow MakeGamertagRow(std::string &gamertag)
{
    return PageRow{"GAMERTAG", profile_creation::FieldKind::GAMERTAG,
                   TextPrompt{"GAMERTAG", ui::KeyboardLayout::TEXT, gamertag.empty(), profile_creation::MOST_GAMERTAG_CHARACTERS}, &gamertag};
}

// The e-mail layout has @, the dot, the underscore and the dash beside the letters.
PageRow MakeEmailRow(const char *label, profile_creation::FieldKind kind, std::string &email)
{
    return PageRow{label, kind, TextPrompt{label, ui::KeyboardLayout::EMAIL, false, profile_creation::MOST_EMAIL_BYTES}, &email};
}

// The registration key on the letters-and-digits layout in capitals, where shift changes the letters alone, in the
// pattern it is mailed in: the keyboard writes its dashes.
PageRow MakeRegistrationKeyRow(std::string &key)
{
    return PageRow{"REGISTRATION KEY", profile_creation::FieldKind::REGISTRATION_KEY,
                   TextPrompt{"REGISTRATION KEY", ui::KeyboardLayout::ALPHANUMERIC, true, profile_creation::MOST_KEY_TYPED, profile_creation::KEY_PATTERN},
                   &key};
}

// The recovery key on the number keypad, in its pattern of ten digits.
PageRow MakeRecoveryKeyRow(std::string &key)
{
    return PageRow{"RECOVERY KEY", profile_creation::FieldKind::RECOVERY_KEY,
                   TextPrompt{"RECOVERY KEY", ui::KeyboardLayout::NUMBER, false, profile_recovery::KEY_DIGITS, profile_recovery::KEY_PATTERN}, &key};
}

// ADD's page: CREATE PROFILE with the gamertag and the registration key, or REQUEST REGISTRATION with the e-mail
// address twice.
profile_creation::Answer ShowAddPage(screen::View &view)
{
    bool pressed = false;
    if (profileEntry.path == profile_creation::Path::COMPLETE) {
        const PageRow rows[] = {MakeGamertagRow(profileEntry.gamertag), MakeRegistrationKeyRow(profileEntry.key)};
        pressed = RunFormPage(view, profile_creation::CREATE_TITLE, rows, profile_creation::CREATE_BUTTON);
    } else {
        const PageRow rows[] = {MakeEmailRow("E-MAIL", profile_creation::FieldKind::EMAIL, profileEntry.email),
                                MakeEmailRow("CONFIRM E-MAIL", profile_creation::FieldKind::EMAIL_CONFIRMATION, profileEntry.emailConfirmation)};
        pressed = RunFormPage(view, profile_creation::REQUEST_TITLE, rows, profile_creation::REQUEST_BUTTON);
    }
    return pressed ? profile_creation::Answer::ACCEPTED : profile_creation::Answer::BACK;
}

// How a request ended.
struct RequestEnd {
    xodk::live::Result result = xodk::live::Result::FAILED;
    uint32_t serviceCode = 0;       // the accounts service's code, or a sealed request's HTTP status
    uint32_t detailCode = 0;        // the sign-in's detail code, and the Kerberos error that ended it
    int32_t ticketServerError = 0;
    bool hasService = true;         // false: the dash knows no registration address for the service, and nothing was asked
    xodk::live::StoredUser user{};  // the profile stored, when one was
};

// How a request's end reads on the screen.
profile_creation::Outcome FindRequestOutcome(profile_creation::Request request, const RequestEnd &end)
{
    if (!end.hasService)
        return profile_creation::Outcome::NO_SERVICE_ADDRESS;
    return profile_creation::FindOutcome(request, end.result);
}

// What a wait asks Live while its request runs: the request's state, and how it is cancelled.
struct RequestWatch {
    xodk::live::Result (*getResult)();
    void (*cancel)();
};

// Waits for the end of the request a start call answered with started, under a wait titled title that B cancels,
// stepping Live and drawing each frame; a start that was refused is the end at once.
xodk::live::Result WaitForRequest(screen::View &view, xodk::live::Result started, const char *title, const RequestWatch &watch)
{
    if (started != xodk::live::Result::SUCCESS)
        return started;
    view.question = title;
    view.questionIsWait = true;
    view.questionCancellable = true;
    xodk::live::Result result = xodk::live::Result::RUNNING;
    while (result == xodk::live::Result::RUNNING) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed && event.button == Button::B)
                watch.cancel();
        }
        static_cast<void>(xodk::live::Update());
        xodk::live::Event liveEvent;
        while (xodk::live::NextEvent(&liveEvent)) {
            // The events are only taken off Live's list: the request's state says how it ended.
        }
        result = watch.getResult();
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    view.question.clear();
    view.questionIsWait = false;
    view.questionCancellable = false;
    return result;
}

// Waits for a profile request (the accounts service's) and takes what it ended with. Live is shut down again
// afterwards: the dash keeps no sign-in and none of Live's memory.
RequestEnd WaitForProfileRequest(screen::View &view, xodk::live::Result started, const char *title)
{
    RequestEnd end;
    end.result = WaitForRequest(view, started, title, RequestWatch{xodk::live::GetProfileRequestResult, xodk::live::CancelProfileRequest});
    if (started == xodk::live::Result::SUCCESS) {
        end.serviceCode = xodk::live::GetProfileServiceCode();
        if (end.result == xodk::live::Result::SUCCESS && !xodk::live::GetNewProfile(&end.user))
            end.result = xodk::live::Result::STORAGE_FAILED;
    }
    // The sign-in's codes are gone with Live's memory: they are taken first.
    xodk::live::Diagnostics diagnostics = xodk::live::GetDiagnostics();
    end.detailCode = diagnostics.detailCode;
    end.ticketServerError = diagnostics.ticketServerError;
    xodk::live::Shutdown();
    return end;
}

// Waits for a sealed request (the service's registration interface), which B cancels, and takes the HTTP status it
// was answered with.
RequestEnd WaitForRegistrationRequest(screen::View &view, xodk::live::Result started, const char *title)
{
    RequestEnd end;
    end.result = WaitForRequest(view, started, title, RequestWatch{xodk::live::GetRegistrationRequestResult, xodk::live::CancelRegistrationRequest});
    if (started == xodk::live::Result::SUCCESS)
        end.serviceCode = xodk::live::GetRegistrationRequestStatus();
    xodk::live::Shutdown();
    return end;
}

// Where service takes its sealed requests: the host its DNS line names, with the port and the key of its entry in
// the dash's table. False for a service the dash has no entry for.
bool FindRegistrationService(const live_services::Service &service, std::string_view live_registration::Endpoints::*path,
                             xodk::live::RegistrationService *where)
{
    const live_registration::Endpoints *endpoints = live_registration::FindEndpoints(service.domain);
    if (endpoints == nullptr)
        return false;
    where->host = service.primaryDns;
    where->port = endpoints->port;
    where->path = endpoints->*path;
    where->publicKey = std::as_bytes(std::span(endpoints->publicKey.data(), endpoints->publicKey.size()));
    return true;
}

// Sends one of the flows' six requests for service and waits for its end: the three sealed ones to the service's
// registration interface, the two profile requests to its accounts service. The key is the registration key or the
// recovery key, by the request.
RequestEnd SendRequest(screen::View &view, const live_services::Service &service, profile_creation::Request request, const std::string &gamertag,
                       const std::string &email, const std::string &key)
{
    using profile_creation::Request;
    const char *title = profile_creation::GetWaitTitle(request);
    if (request == Request::CREATION) {
        xodk::live::NewProfile profile;
        profile.gamertag = gamertag;
        profile.voucher = key;
        return WaitForProfileRequest(view, xodk::live::StartCreateProfile(profile), title);
    }
    if (request == Request::RECOVERY) {
        // The recovery key travels in the request's card number, as the service takes it; every other proof is empty.
        xodk::live::ProfileRecovery recovery;
        recovery.gamertag = gamertag;
        recovery.cardNumber = key;
        return WaitForProfileRequest(view, xodk::live::StartRecoverProfile(recovery), title);
    }
    xodk::live::Result started = xodk::live::Result::FAILED;
    bool hasService = false;
    if (request == Request::REGISTRATION_REQUEST) {
        xodk::live::RegistrationRequest asked;
        asked.email = email;
        hasService = FindRegistrationService(service, &live_registration::Endpoints::requestPath, &asked.service);
        if (hasService)
            started = xodk::live::StartRegistrationRequest(asked);
    } else if (request == Request::RECOVERY_KEY_REQUEST) {
        xodk::live::RecoveryKeyRequest asked;
        asked.gamertag = gamertag;
        hasService = FindRegistrationService(service, &live_registration::Endpoints::recoveryPath, &asked.service);
        if (hasService)
            started = xodk::live::StartRecoveryKeyRequest(asked);
    } else {
        xodk::live::ConsoleRegistration registration;
        if (request == Request::RECOVERY_REGISTRATION) {
            registration.gamertag = gamertag;
            registration.recoveryKey = key;
        } else {
            registration.registrationKey = key;
        }
        hasService = FindRegistrationService(service, &live_registration::Endpoints::consolePath, &registration.service);
        if (hasService)
            started = xodk::live::StartConsoleRegistration(registration);
    }
    RequestEnd end = WaitForRegistrationRequest(view, started, title);
    end.hasService = hasService;
    return end;
}

// A request's end told to the person and to the activity log (the gamertag and the user id, never a key or an
// address): a profile that was stored is read into the list and highlighted; a registered console is logged alone,
// since the flow goes on; any other success is a notice. Anything else is a notice whose title names the step that
// failed and whose lines say what went wrong, and one line of the log with the step, Live's words for the result and
// the codes.
void ReportOutcome(screen::View &view, const std::vector<live_services::Service> &services, profile_creation::Request request, const RequestEnd &end,
                   profile_creation::Outcome outcome, const std::string &gamertag)
{
    using profile_creation::Outcome;
    profile_creation::RequestFacts facts;
    facts.serviceCode = end.serviceCode;
    facts.detailCode = end.detailCode;
    facts.ticketServerError = end.ticketServerError;
    facts.description = xodk::live::DescribeResult(end.result);
    if (outcome == Outcome::NO_CONSOLE_CREDENTIALS)
        facts.console = xodk::live::GetConsoleCredentialsStatus();
    const profile_creation::Notice notice = profile_creation::ComposeNotice(request, outcome, facts, gamertag);
    // A request for a registration has no gamertag: the log names none.
    const std::string who = gamertag.empty() ? std::string("registration") : "profile " + gamertag;
    if (outcome == Outcome::CREATED || outcome == Outcome::RECOVERED) {
        Log(LogKind::SUCCESS, "Xbox Live %s (%s) %s", who.c_str(), live_profiles::FormatUserId(end.user.id).c_str(),
            outcome == Outcome::CREATED ? "created" : "recovered");
        LoadProfiles(view);
        const std::vector<int> shown = ListShownProfiles(view, services);
        for (size_t row = 0; row < shown.size(); row++) {
            if (view.profiles[static_cast<size_t>(shown[row])].id == end.user.id)
                view.liveProfile = live_profiles::Selection{static_cast<int>(row), false, 0};
        }
    } else if (profile_creation::IsInformation(outcome)) {
        Log(LogKind::INFO, "Xbox Live %s: %s", who.c_str(), notice.title.c_str());
    } else {
        Log(LogKind::FAILURE, "%s", profile_creation::FormatFailureLog(request, outcome, facts, gamertag).c_str());
    }
    if (outcome != Outcome::REGISTERED)
        Notify(view, notice.title, notice.detail);
}

// ADD: a profile at the highlighted and active service, step by step (profile_creation::GetNextStep): whether the
// person has a registration key; without one the page with the e-mail address and the request for a registration;
// with one the page with the gamertag and the key, the console's registration with the key, then the creation. A
// request that did not succeed goes back to the page with its texts; they stay for the next ADD too, but for a
// profile that was created.
void AddProfile(screen::View &view, const std::vector<live_services::Service> &services)
{
    using profile_creation::Answer;
    using profile_creation::Outcome;
    using profile_creation::Step;
    // A copy: the dialogs draw while the settings may be read again.
    const live_services::Service service = services[static_cast<size_t>(view.liveSelected)];
    Step step = Step::ASK_KEY;
    while (step != Step::DONE) {
        Answer answer = Answer::ACCEPTED;
        if (step == Step::ASK_KEY) {
            answer = AskRegistrationKey(view);
        } else if (step == Step::PAGE) {
            answer = ShowAddPage(view);
        } else {
            profile_creation::Request request = profile_creation::GetStepRequest(step);
            bool named = profileEntry.path == profile_creation::Path::COMPLETE;
            RequestEnd end = SendRequest(view, service, request, profileEntry.gamertag, profileEntry.email, profile_creation::FormatKey(profileEntry.key));
            Outcome outcome = FindRequestOutcome(request, end);
            ReportOutcome(view, services, request, end, outcome, named ? profileEntry.gamertag : std::string());
            answer = profile_creation::IsInformation(outcome) ? Answer::ACCEPTED : Answer::REJECTED;
            if (outcome == Outcome::CREATED)
                profileEntry = ProfileEntry{};
        }
        step = profile_creation::GetNextStep(step, profileEntry.path, answer);
    }
}

// --- RECOVER: a profile of the active service onto this console (profile_recovery.hpp)

// What RECOVER keeps between its steps; the gamertag also from one attempt to the next.
struct RecoveryEntry {
    std::string gamertag;
    std::string key;
};

RecoveryEntry recoveryEntry;

// RECOVER's pages: SEND RECOVERY KEY with the gamertag, or RECOVER PROFILE with the gamertag and the key.
profile_creation::Answer ShowRecoveryPage(screen::View &view, bool withKey)
{
    bool pressed = false;
    if (withKey) {
        const PageRow rows[] = {MakeGamertagRow(recoveryEntry.gamertag), MakeRecoveryKeyRow(recoveryEntry.key)};
        pressed = RunFormPage(view, profile_recovery::RECOVER_TITLE, rows, profile_recovery::RECOVER_BUTTON);
    } else {
        const PageRow rows[] = {MakeGamertagRow(recoveryEntry.gamertag)};
        pressed = RunFormPage(view, profile_recovery::SEND_TITLE, rows, profile_recovery::SEND_BUTTON);
    }
    return pressed ? profile_creation::Answer::ACCEPTED : profile_creation::Answer::BACK;
}

// RECOVER: step by step (profile_recovery::GetNextStep): whether the person has a recovery key; the page that asks
// the service to send one, or the page with the gamertag (the one typed last to start with) and the key, the
// console's registration with them, then the recovery. A key that was sent leads to the page with the key; a wrong
// key stays there; an expired one leads to sending a new one.
void RecoverProfile(screen::View &view, const std::vector<live_services::Service> &services)
{
    using profile_creation::Answer;
    using profile_creation::Outcome;
    using profile_recovery::Reply;
    using profile_recovery::Step;
    // A copy: the dialogs draw while the settings may be read again.
    const live_services::Service service = services[static_cast<size_t>(view.liveSelected)];
    recoveryEntry.key.clear();
    Step step = Step::ASK_KEY;
    while (step != Step::DONE) {
        Answer answer = Answer::ACCEPTED;
        Reply reply = Reply::NONE;
        if (step == Step::ASK_KEY) {
            answer = AskYesNoLeave(view, profile_recovery::KEY_QUESTION);
        } else if (step == Step::SEND_PAGE || step == Step::RECOVER_PAGE) {
            answer = ShowRecoveryPage(view, step == Step::RECOVER_PAGE);
        } else {
            profile_creation::Request request = profile_recovery::GetStepRequest(step);
            RequestEnd end = SendRequest(view, service, request, recoveryEntry.gamertag, {}, recoveryEntry.key);
            Outcome outcome = FindRequestOutcome(request, end);
            reply = profile_recovery::ClassifyReply(outcome, end.serviceCode);
            ReportOutcome(view, services, request, end, outcome, recoveryEntry.gamertag);
            // A key is used once: when the profile is recovered or the key has expired, the next one is typed from nothing.
            if (reply == Reply::RECOVERED || reply == Reply::KEY_EXPIRED)
                recoveryEntry.key.clear();
        }
        step = profile_recovery::GetNextStep(step, answer, reply);
    }
}

// A on the highlighted action, while the highlighted service and the active one allow it.
void PressProfileAction(screen::View &view, const std::vector<live_services::Service> &services, live_profiles::Action action)
{
    int active = screen::FindActiveLiveService(view.address);
    if (!live_profiles::GetActionState(action, services, view.liveSelected, active).enabled)
        return;
    if (action == live_profiles::Action::ADD)
        AddProfile(view, services);
    else if (action == live_profiles::Action::RECOVER)
        RecoverProfile(view, services);
}

// --- The profile dialog (live_friends.hpp)

// The controller port the dialog signs its profile in on.
constexpr int FRIENDS_PORT = 0;
static_assert(live_friends::MOST_FRIENDS == xodk::live::MAX_FRIENDS);

// The dialog's sign-in and what it has asked of Live. One sign-in exists at a time, and only while the dialog is
// open: every way out of the dialog ends it (EndFriendsSession), so ADD, RECOVER and a service switch never meet one.
struct FriendsSession {
    bool held = false;      // Live holds the dialog's sign-in, or the memory a refused one took
    uint64_t user = 0;      // the dialog's profile
    std::string gamertag;   // and its gamertag, for the log
    std::array<xodk::live::PasscodeInput, xodk::live::PASSCODE_INPUTS> passcode{};  // as entered, for a profile with one
    uint64_t loadingSince = 0;  // Ticks when the list began to load
    live_friends::Change change = live_friends::Change::NONE;  // the row's action that runs
    bool requesting = false;    // a request by gamertag waits for the service's verdict
    bool focusMoved = false;    // the D-pad was pressed: the highlight stays where the person put it
    std::string noticeTitle;    // a failure Live reported during a step, which the dialog's loop shows as a notice
    std::string noticeDetail;
};

FriendsSession friendsSession;

// The friends the highlight moves along: the list while it is shown.
std::span<const live_friends::Entry> ListDialogFriends(const screen::ProfileDialog &dialog)
{
    size_t count = dialog.phase == live_friends::Phase::READY ? dialog.friendCount : 0;
    return std::span<const live_friends::Entry>(dialog.friends.data(), count);
}

bool HasPaneButton(const screen::ProfileDialog &dialog)
{
    return live_friends::GetPaneButton(dialog.phase) != nullptr;
}

// Sets what the friends pane shows: the phase, its line (the phase's own when none is given) and the line under it.
void SetPhase(screen::ProfileDialog &dialog, live_friends::Phase phase, std::string_view line = {}, std::string_view detail = {})
{
    dialog.phase = phase;
    dialog.line.assign(line.empty() ? std::string_view(live_friends::GetPhaseLine(phase)) : line);
    dialog.detail.assign(detail);
    dialog.focus = live_friends::ClampFocus(dialog.focus, ListDialogFriends(dialog), HasPaneButton(dialog));
}

// Reads the signed-in profile's friends into the dialog, in Live's order, and keeps the highlight on the user it was
// on. The buffers are kept: a list that changes allocates nothing.
void ReadFriends(screen::ProfileDialog &dialog)
{
    static std::array<xodk::live::Friend, xodk::live::MAX_FRIENDS> friends;
    bool onRow = dialog.focus.area == live_friends::Area::ROW && static_cast<size_t>(dialog.focus.row) < dialog.friendCount;
    uint64_t focused = onRow ? dialog.friends[static_cast<size_t>(dialog.focus.row)].id : 0;
    size_t count = xodk::live::GetFriends(FRIENDS_PORT, friends);
    for (size_t index = 0; index < count; index++) {
        live_friends::Entry &entry = dialog.friends[index];
        entry.id = friends[index].id;
        entry.gamertag = friends[index].gamertag;
        entry.online = friends[index].online;
        entry.requestSent = friends[index].requestSent;
        entry.requestReceived = friends[index].requestReceived;
        entry.titleId = friends[index].titleId;
        // A title the dialog has named before shows its name at once; a new one is named in the frames that follow.
        entry.titleName = live_friends::IsInTitle(entry) ? live_friends::FindTitleName(dialog.titleNames, entry.titleId) : -1;
    }
    dialog.friendCount = count;
    dialog.focus = live_friends::KeepFocus(dialog.focus, focused, ListDialogFriends(dialog), HasPaneButton(dialog));
}

// Names the titles the listed friends are in that the dialog has not named yet, in capitals as a row shows them
// (live_friends::ChooseTitleName): from the title folders' scanned titles, which reads nothing, else from the saved
// data the console holds of the title, which reads one small file or two; after such a read the rest waits for the
// next frame, so a list of friends in many titles never holds a frame for more than one lookup.
void NamePendingTitles(screen::View &view)
{
    screen::ProfileDialog &dialog = view.profileDialog;
    static std::string capitals;
    for (size_t index = 0; index < dialog.friendCount; index++) {
        live_friends::Entry &entry = dialog.friends[index];
        if (!live_friends::IsInTitle(entry) || entry.titleName >= 0)
            continue;
        bool readDisk = false;
        int place = live_friends::FindTitleName(dialog.titleNames, entry.titleId);
        if (place < 0) {
            std::string_view scanned = titles::FindTitleName(view.titleList, entry.titleId);
            std::string saved;
            if (scanned.empty()) {
                readDisk = true;
                if (!xodk::console::saves::ReadTitleName(entry.titleId, &saved))
                    saved.clear();
            }
            const std::string name = live_friends::ChooseTitleName(entry.titleId, scanned, saved, xodk::title::GetTitleId());
            std::string_view shown = ui::UpperCase(name, capitals);
            place = live_friends::AddTitleName(dialog.titleNames, entry.titleId, shown);
            if (place < 0) {
                // The names are full of titles friends have left: they start over, and the listed ones are named again.
                dialog.titleNames.count = 0;
                for (size_t other = 0; other < dialog.friendCount; other++)
                    dialog.friends[other].titleName = -1;
                place = live_friends::AddTitleName(dialog.titleNames, entry.titleId, shown);
            }
        }
        entry.titleName = place;
        if (readDisk)
            return;
    }
}

// Ends the dialog's sign-in: the list is no longer watched (Live writes it to the hard disk as it signs out), the
// service is told, and Live's memory is freed, as after ADD's and RECOVER's requests. The requests under way end
// with it. Nothing to do without a sign-in.
void EndFriendsSession(screen::ProfileDialog &dialog)
{
    if (!friendsSession.held)
        return;
    xodk::live::StopWatchingFriends(FRIENDS_PORT);
    xodk::live::SignOut();
    xodk::live::Shutdown();
    friendsSession.held = false;
    friendsSession.change = live_friends::Change::NONE;
    friendsSession.requesting = false;
    dialog.status = "";
    dialog.friendCount = 0;
}

// The pane after a sign-in that failed or ended: the step and why, on the screen and in the log, with the sign-in
// ended.
void FailFriendsSession(screen::ProfileDialog &dialog, const char *step, xodk::live::Result result)
{
    // The service's code is gone with Live's memory: it is taken first.
    const std::string reason =
        live_friends::DescribeFailure(live_friends::Change::NONE, result, xodk::live::GetServiceCode(), xodk::live::DescribeResult(result));
    Log(LogKind::FAILURE, "Xbox Live profile %s: %s: %s", friendsSession.gamertag.c_str(), step, reason.c_str());
    EndFriendsSession(dialog);
    SetPhase(dialog, live_friends::Phase::FAILED, step, reason);
}

// Starts signing the dialog's profile in, with the pass code as entered when it has one. Friends run on presence,
// which every sign-in has: no other service is asked for.
void StartFriendsSignIn(screen::ProfileDialog &dialog)
{
    xodk::live::SignInOptions options;
    options.players[FRIENDS_PORT].user = friendsSession.user;
    options.players[FRIENDS_PORT].passcode = friendsSession.passcode;
    options.matchmaking = false;
    xodk::live::Result started = xodk::live::StartSignIn(options);
    // A start that was refused may have taken Live's memory: the failure frees it as it ends the session.
    friendsSession.held = true;
    if (started != xodk::live::Result::SUCCESS) {
        FailFriendsSession(dialog, live_friends::SIGN_IN_FAILED, started);
        return;
    }
    Log(LogKind::INFO, "Xbox Live profile %s: signing in for its friends list", friendsSession.gamertag.c_str());
    SetPhase(dialog, live_friends::Phase::SIGNING_IN);
}

// The friends pane as the dialog opens, and as its button tries again after a failure: why it cannot be used, the
// pass code's button, or the sign-in.
void OpenFriendsPane(screen::View &view, const std::vector<live_services::Service> &services, const live_profiles::Profile &profile)
{
    screen::ProfileDialog &dialog = view.profileDialog;
    int active = screen::FindActiveLiveService(view.address);
    const live_friends::Availability availability =
        live_friends::GetAvailability(services, view.liveSelected, active, profile.verified, screen::GetLiveAvailability());
    live_friends::Phase phase = live_friends::GetOpeningPhase(availability.enabled, profile.requiresPasscode);
    if (phase == live_friends::Phase::SIGNING_IN)
        StartFriendsSignIn(dialog);
    else
        SetPhase(dialog, phase, availability.reason);
}

// A change or a request by gamertag that failed, at its start or at its end: a notice for the dialog's loop, and a
// line of the log.
void ReportFriendsFailure(live_friends::Change change, xodk::live::Result result)
{
    friendsSession.noticeTitle = live_friends::GetFailureTitle(change);
    friendsSession.noticeDetail = live_friends::DescribeFailure(change, result, xodk::live::GetServiceCode(), xodk::live::DescribeResult(result));
    Log(LogKind::FAILURE, "Xbox Live profile %s: friends: %s: %s", friendsSession.gamertag.c_str(), friendsSession.noticeTitle.c_str(),
        friendsSession.noticeDetail.c_str());
}

// The end of the change that ran, or of the request by gamertag: the status line follows, and a failure is reported.
void EndFriendsChange(screen::ProfileDialog &dialog, live_friends::Change change, xodk::live::Result result)
{
    if (change == live_friends::Change::REQUEST)
        friendsSession.requesting = false;
    else
        friendsSession.change = live_friends::Change::NONE;
    dialog.status = live_friends::GetStatusLine(friendsSession.requesting, friendsSession.change);
    if (result != xodk::live::Result::SUCCESS)
        ReportFriendsFailure(change, result);
}

void StepProfileDialog(screen::View &view)
{
    using live_friends::Command;
    using live_friends::Phase;
    screen::ProfileDialog &dialog = view.profileDialog;
    if (!dialog.open || !friendsSession.held)
        return;
    // A network that went down ends the sign-in at once: the pane then says what the tab says.
    if (live_profiles::Availability network = screen::GetLiveAvailability(); !network.enabled) {
        EndFriendsSession(dialog);
        SetPhase(dialog, Phase::UNAVAILABLE, network.reason);
        return;
    }
    live_friends::SessionFacts facts;
    facts.signIn = xodk::live::Update();
    xodk::live::Event event;
    while (xodk::live::NextEvent(&event)) {
        if (event.kind == xodk::live::EventKind::FRIENDS_CHANGED)
            facts.listChanged = true;
        else if (event.kind == xodk::live::EventKind::FRIENDS_REQUEST_DONE)
            EndFriendsChange(dialog, friendsSession.change, event.result);
        else if (event.kind == xodk::live::EventKind::GAMERTAG_REQUEST_DONE)
            EndFriendsChange(dialog, live_friends::Change::REQUEST, event.result);
    }
    facts.loadingMilliseconds = Ticks() - friendsSession.loadingSince;
    bool wasLoading = dialog.phase == Phase::LOADING;
    live_friends::Step step = live_friends::GetNextStep(dialog.phase, facts);
    switch (step.command) {
    case Command::NONE:
        break;
    case Command::WATCH: {
        xodk::live::Result watching = xodk::live::WatchFriends(FRIENDS_PORT);
        if (watching != xodk::live::Result::SUCCESS) {
            FailFriendsSession(dialog, live_friends::FRIENDS_NOT_LOADED, watching);
            break;
        }
        friendsSession.loadingSince = Ticks();
        SetPhase(dialog, step.phase);
        break;
    }
    case Command::READ_LIST:
        if (wasLoading)
            SetPhase(dialog, step.phase);
        ReadFriends(dialog);
        if (wasLoading) {
            Log(LogKind::SUCCESS, "Xbox Live profile %s: signed in, %u in its friends list", friendsSession.gamertag.c_str(),
                static_cast<unsigned>(dialog.friendCount));
            // The highlight goes to the friends as they show, unless the person has moved it.
            if (!friendsSession.focusMoved) {
                dialog.focus.area = dialog.friendCount > 0 ? live_friends::Area::ROW : live_friends::Area::BUTTON;
                dialog.focus = live_friends::ClampFocus(dialog.focus, ListDialogFriends(dialog), HasPaneButton(dialog));
            }
        }
        break;
    case Command::END_SESSION:
        FailFriendsSession(dialog, dialog.phase == Phase::SIGNING_IN ? live_friends::SIGN_IN_FAILED : live_friends::SIGNED_OUT,
                           xodk::live::GetSignInResult());
        break;
    }
    if (dialog.phase == Phase::READY)
        NamePendingTitles(view);
}

// A on a row's action: REMOVE asks first; the action is then started for the row's user, and a start Live refuses is
// told at once. One change runs at a time: while one does, the status line says so and the press is not taken.
void PressFriendRow(screen::View &view)
{
    using live_friends::RowAction;
    screen::ProfileDialog &dialog = view.profileDialog;
    if (dialog.phase != live_friends::Phase::READY || static_cast<size_t>(dialog.focus.row) >= dialog.friendCount
        || friendsSession.change != live_friends::Change::NONE)
        return;
    // A copy: the list may change under the question.
    const live_friends::Entry entry = dialog.friends[static_cast<size_t>(dialog.focus.row)];
    live_friends::Row row = live_friends::DescribeRow(entry);
    RowAction action = row.actions[static_cast<size_t>(std::clamp(dialog.focus.action, 0, row.actionCount - 1))];
    const std::string gamertag = entry.gamertag.data();
    if (action == RowAction::REMOVE && !Confirm(view, live_friends::FormatRemoveQuestion(gamertag)))
        return;
    // The sign-in may have ended under the question.
    if (dialog.phase != live_friends::Phase::READY)
        return;
    xodk::live::Result started = xodk::live::Result::FAILED;
    if (action == RowAction::ACCEPT)
        started = xodk::live::AnswerFriendRequest(FRIENDS_PORT, entry.id, xodk::live::RequestAnswer::ACCEPT);
    else if (action == RowAction::DECLINE)
        started = xodk::live::AnswerFriendRequest(FRIENDS_PORT, entry.id, xodk::live::RequestAnswer::DECLINE);
    else
        started = xodk::live::RemoveFriend(FRIENDS_PORT, entry.id);
    live_friends::Change change = live_friends::GetChange(action);
    if (started != xodk::live::Result::SUCCESS) {
        ReportFriendsFailure(change, started);
        return;
    }
    Log(LogKind::INFO, "Xbox Live profile %s: friend %s: %s", friendsSession.gamertag.c_str(), gamertag.c_str(), live_friends::GetRowActionLabel(action));
    friendsSession.change = change;
    dialog.status = live_friends::GetStatusLine(friendsSession.requesting, friendsSession.change);
    // An entry that was removed or declined leaves Live's list at once.
    ReadFriends(dialog);
}

// ADD FRIEND: a gamertag typed on the keyboard, checked as CREATE PROFILE's page checks one, then the request by
// gamertag, whose verdict comes through the list (up to a minute; the status line says it is under way).
void AddFriend(screen::View &view)
{
    screen::ProfileDialog &dialog = view.profileDialog;
    if (friendsSession.requesting)
        return;
    std::string gamertag;
    if (!TypeText(view, TextPrompt{"GAMERTAG", ui::KeyboardLayout::TEXT, true, profile_creation::MOST_GAMERTAG_CHARACTERS}, gamertag))
        return;
    const std::string problem = profile_creation::GetFieldProblem(profile_creation::FieldKind::GAMERTAG, gamertag);
    if (!problem.empty()) {
        Notify(view, live_friends::GetFailureTitle(live_friends::Change::REQUEST), problem);
        return;
    }
    // The sign-in may have ended under the keyboard.
    if (dialog.phase != live_friends::Phase::READY)
        return;
    xodk::live::Result started = xodk::live::RequestFriendByGamertag(FRIENDS_PORT, gamertag);
    if (started != xodk::live::Result::SUCCESS) {
        ReportFriendsFailure(live_friends::Change::REQUEST, started);
        return;
    }
    Log(LogKind::INFO, "Xbox Live profile %s: friend request to %s", friendsSession.gamertag.c_str(), gamertag.c_str());
    friendsSession.requesting = true;
    dialog.status = live_friends::GetStatusLine(friendsSession.requesting, friendsSession.change);
}

// The pass code's input a button is; none for a button that is no input.
std::optional<xodk::live::PasscodeInput> FindPasscodeInput(Button button)
{
    using xodk::live::PasscodeInput;
    switch (button) {
    case Button::DPAD_UP:
        return PasscodeInput::DPAD_UP;
    case Button::DPAD_DOWN:
        return PasscodeInput::DPAD_DOWN;
    case Button::DPAD_LEFT:
        return PasscodeInput::DPAD_LEFT;
    case Button::DPAD_RIGHT:
        return PasscodeInput::DPAD_RIGHT;
    case Button::X:
        return PasscodeInput::X;
    case Button::Y:
        return PasscodeInput::Y;
    case Button::LEFT_TRIGGER:
        return PasscodeInput::LEFT_TRIGGER;
    case Button::RIGHT_TRIGGER:
        return PasscodeInput::RIGHT_TRIGGER;
    default:
        return std::nullopt;
    }
}

// ENTER PASS CODE: takes the four inputs from the pad (B leaves), checks them on the console (live::CheckPasscode;
// the code never leaves it) and signs the profile in with them. Wrong ones are said, and the button asks again.
void EnterPasscode(screen::View &view)
{
    screen::ProfileDialog &dialog = view.profileDialog;
    SetPhase(dialog, live_friends::Phase::ENTERING_PASSCODE);
    dialog.passcodeInputs = 0;
    while (dialog.passcodeInputs < static_cast<int>(xodk::live::PASSCODE_INPUTS)) {
        gamepad::ButtonEvent event;
        while (dialog.passcodeInputs < static_cast<int>(xodk::live::PASSCODE_INPUTS) && gamepad::NextButtonEvent(&event)) {
            if (!event.pressed || event.repeat)
                continue;
            if (event.button == Button::B) {
                SetPhase(dialog, live_friends::Phase::NEEDS_PASSCODE);
                return;
            }
            if (std::optional<xodk::live::PasscodeInput> input = FindPasscodeInput(event.button)) {
                friendsSession.passcode[static_cast<size_t>(dialog.passcodeInputs)] = *input;
                dialog.passcodeInputs++;
            }
        }
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!xodk::live::CheckPasscode(friendsSession.user, friendsSession.passcode)) {
        SetPhase(dialog, live_friends::Phase::NEEDS_PASSCODE, {}, live_friends::WRONG_PASSCODE);
        return;
    }
    StartFriendsSignIn(dialog);
}

// DELETE: asks, ends the dialog's sign-in (Live refuses a delete while one stands), then removes the profile from the
// console's hard disk with what the console keeps of it (xodk::live::DeleteStoredUser), and reads the list again.
// False when the question was answered with no: nothing has changed.
bool DeleteProfile(screen::View &view, const live_profiles::Profile &profile)
{
    const uint64_t user = profile.id;
    const std::string gamertag = profile.gamertag;
    if (!ConfirmWarning(view, live_profiles::FormatDeleteQuestion(gamertag), live_profiles::DELETE_DETAIL, ""))
        return false;
    EndFriendsSession(view.profileDialog);
    xodk::live::Result deleted = xodk::live::DeleteStoredUser(user);
    if (deleted == xodk::live::Result::SUCCESS) {
        Log(LogKind::SUCCESS, "Xbox Live profile %s (%s) deleted", gamertag.c_str(), live_profiles::FormatUserId(user).c_str());
    } else {
        Log(LogKind::FAILURE, "Xbox Live profile %s not deleted: %s", gamertag.c_str(), xodk::live::DescribeResult(deleted));
        Notify(view, "Not deleted", deleted == xodk::live::Result::BUSY ? "Sign-in under way" : xodk::live::DescribeResult(deleted));
    }
    LoadProfiles(view);
    return true;
}

// The direction a D-pad button is; none for the other buttons.
std::optional<live_profiles::Direction> FindDirection(Button button)
{
    switch (button) {
    case Button::DPAD_UP:
        return live_profiles::Direction::UP;
    case Button::DPAD_DOWN:
        return live_profiles::Direction::DOWN;
    case Button::DPAD_LEFT:
        return live_profiles::Direction::LEFT;
    case Button::DPAD_RIGHT:
        return live_profiles::Direction::RIGHT;
    default:
        return std::nullopt;
    }
}

// A press in the dialog: B closes it; the D-pad moves the highlight (live_friends::MoveFocus); A presses what is
// highlighted: DELETE while it is enabled, a row's action, or the friends pane's button.
void PressOnProfileDialog(screen::View &view, const std::vector<live_services::Service> &services, const live_profiles::Profile &profile, Button button)
{
    using live_friends::Phase;
    screen::ProfileDialog &dialog = view.profileDialog;
    if (button == Button::B) {
        dialog.open = false;
        return;
    }
    if (std::optional<live_profiles::Direction> direction = FindDirection(button)) {
        friendsSession.focusMoved = true;
        live_friends::MoveFocus(dialog.focus, *direction, ListDialogFriends(dialog), HasPaneButton(dialog));
        return;
    }
    if (button != Button::A)
        return;
    switch (dialog.focus.area) {
    case live_friends::Area::PROFILE:
        if (dialog.deleteState.enabled && DeleteProfile(view, profile))
            dialog.open = false;
        break;
    case live_friends::Area::ROW:
        PressFriendRow(view);
        break;
    case live_friends::Area::BUTTON:
        if (dialog.phase == Phase::READY)
            AddFriend(view);
        else if (dialog.phase == Phase::NEEDS_PASSCODE)
            EnterPasscode(view);
        else if (dialog.phase == Phase::FAILED)
            OpenFriendsPane(view, services, profile);
        break;
    }
}

// A on a profile's row: the profile dialog over the screen, until B closes it, its profile is deleted or the PC asks
// for a launch. For a profile of the active service the dialog signs the profile in and shows its friends, stepping
// Live each frame; it signs out as it closes, whatever closes it.
void ShowProfileDialog(screen::View &view, const std::vector<live_services::Service> &services, const live_profiles::Profile &chosen)
{
    // A copy: the profiles are read again after a delete.
    const live_profiles::Profile profile = chosen;
    screen::ProfileDialog &dialog = view.profileDialog;
    live_friends::FillPattern(ui::Translate(live_friends::HEADING_PATTERN), profile.gamertag, dialog.heading);
    dialog.facts = live_profiles::ListProfileFacts(profile, services);
    dialog.deleteState = live_profiles::GetActionState(live_profiles::Action::DELETE_PROFILE, services, view.liveSelected,
                                                       screen::FindActiveLiveService(view.address));
    dialog.focus = live_friends::Focus{};
    dialog.friendCount = 0;
    dialog.titleNames.count = 0;
    dialog.status = "";
    dialog.open = true;
    friendsSession = FriendsSession{};
    friendsSession.user = profile.id;
    friendsSession.gamertag = profile.gamertag;
    OpenFriendsPane(view, services, profile);
    while (dialog.open) {
        gamepad::ButtonEvent event;
        while (dialog.open && gamepad::NextButtonEvent(&event)) {
            // Held up and down repeat along the friends; nothing else does.
            bool repeats = event.button == Button::DPAD_UP || event.button == Button::DPAD_DOWN;
            if (event.pressed && (!event.repeat || repeats))
                PressOnProfileDialog(view, services, profile, event.button);
        }
        if (!dialog.open)
            break;
        // A launch the PC asks for (a deploy's) is not kept waiting: the dialog closes for it.
        if (std::optional<Request> request = TakeRequest()) {
            EndFriendsSession(dialog);
            dialog.open = false;
            CarryOut(view, *request);
            return;
        }
        StepProfileDialog(view);
        if (!friendsSession.noticeTitle.empty()) {
            const std::string title = std::move(friendsSession.noticeTitle);
            const std::string detail = std::move(friendsSession.noticeDetail);
            friendsSession.noticeTitle.clear();
            friendsSession.noticeDetail.clear();
            Notify(view, title, detail);
        }
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EndFriendsSession(dialog);
    dialog.open = false;
}

// The profiles panel: the D-pad moves along the list and the actions, and left out of them to the services; on a
// profile's row A opens the profile dialog; on the actions A presses the highlighted one.
void PressOnProfiles(screen::View &view, const std::vector<live_services::Service> &services, Button button)
{
    const std::vector<int> shown = ListShownProfiles(view, services);
    int count = static_cast<int>(shown.size());
    view.liveProfile = live_profiles::ClampSelection(view.liveProfile, count);
    bool leaves = false;
    if (std::optional<live_profiles::Direction> direction = FindDirection(button)) {
        leaves = live_profiles::MoveSelection(view.liveProfile, *direction, count);
    } else if (button == Button::A && view.liveProfile.onActions) {
        PressProfileAction(view, services, static_cast<live_profiles::Action>(view.liveProfile.action));
    } else if (button == Button::A) {
        ShowProfileDialog(view, services, view.profiles[static_cast<size_t>(shown[static_cast<size_t>(view.liveProfile.profile)])]);
    }
    if (leaves)
        view.livePane = live_profiles::Pane::SERVICE;
}

// A on a service that is not the active one: asks, then makes it the active one as ApplyLiveService saves it.
void EnableLiveService(screen::View &view, const std::vector<live_services::Service> &services, int row)
{
    const live_services::Service &service = services[static_cast<size_t>(row)];
    bool fixedAddress = view.address.saved.manual;
    if (row == screen::FindActiveLiveService(view.address) || !live_services::CanChoose(service, fixedAddress))
        return;
    // A plain question: the warning's look is for what removes something.
    if (!Confirm(view, live_profiles::FormatEnableQuestion(service.label), live_profiles::ENABLE_DETAIL))
        return;
    screen::SetDnsSetting(view.address, live_services::PickService(services, screen::GetDnsSetting(view.address.saved), fixedAddress, row, true));
    ApplyLiveService(view);
    // Saved or not, the DNS servers as edited are the saved ones again: the tab leaves no change pending on IP ADDRESS.
    screen::SetDnsSetting(view.address, screen::GetDnsSetting(view.address.saved));
}

// The XBOX LIVE tab: the panel with the focus takes the press. In the services panel up and down move the highlight,
// which the profiles panel follows; right goes to that panel; A enables the highlighted service and Y
// opens its details.
void PressOnLive(screen::View &view, Button button)
{
    // Without a network (no address yet, no cable) the tab is greyed out and takes no press.
    if (!screen::GetLiveAvailability().enabled)
        return;
    const std::vector<live_services::Service> services = screen::ListLiveServices();
    int last = static_cast<int>(services.size()) - 1;
    view.liveSelected = std::clamp(view.liveSelected, 0, last);
    if (view.livePane == live_profiles::Pane::PROFILES) {
        PressOnProfiles(view, services, button);
        return;
    }
    int row = view.liveSelected;
    if (button == Button::DPAD_UP)
        row = std::max(0, row - 1);
    else if (button == Button::DPAD_DOWN)
        row = std::min(last, row + 1);
    if (row != view.liveSelected) {
        // Another service's list: its highlight starts at the top.
        view.liveSelected = row;
        view.liveProfile = live_profiles::Selection{};
    } else if (button == Button::DPAD_RIGHT) {
        view.livePane = live_profiles::Pane::PROFILES;
        view.liveProfile = live_profiles::EnterSelection(static_cast<int>(ListShownProfiles(view, services).size()));
    } else if (button == Button::A) {
        EnableLiveService(view, services, row);
    } else if (button == Button::Y) {
        // The service's details, where its DNS servers are: the rows show names only. Copies: the notice draws
        // while the settings may be read again.
        const std::string name = services[static_cast<size_t>(row)].label;
        const std::string details = screen::DescribeLiveService(view.address, row);
        Notify(view, name, details);
    }
}

void ScrollLog(screen::View &view, int lines)
{
    size_t shown = screen::GetLogLinesShown();
    size_t most = GetLogLineCount() > shown ? GetLogLineCount() - shown : 0;
    if (lines > 0)
        view.logScroll = std::min(most, view.logScroll + static_cast<size_t>(lines));
    else
        view.logScroll = view.logScroll > static_cast<size_t>(-lines) ? view.logScroll - static_cast<size_t>(-lines) : 0;
}

void PressOnLog(screen::View &view, Button button)
{
    int page = static_cast<int>(std::max<size_t>(1, screen::GetLogLinesShown() - 1));
    if (button == Button::DPAD_UP)
        ScrollLog(view, 1);
    else if (button == Button::DPAD_DOWN)
        ScrollLog(view, -1);
    else if (button == Button::DPAD_LEFT)
        ScrollLog(view, page);
    else if (button == Button::DPAD_RIGHT)
        ScrollLog(view, -page);
}

// The file name alone from an extension's file: "oxos_gdb.xos" from a full path.
std::string FileNameOf(const std::string &file)
{
    size_t slash = file.find_last_of("\\/");
    return slash == std::string::npos ? file : file.substr(slash + 1);
}

// APPLY on EXTENSIONS: after asking, turns the extensions whose radio buttons changed on or off in oxos_extensions.ini,
// then starts the dash again, which is when the kernel loads or leaves them. Extensions are never loaded or unloaded while a title
// runs: their hooks bind to the title's imports as it loads.
void ApplyExtensions(screen::View &view, const std::vector<extensions::Extension> &list)
{
    if (!Confirm(view, RESTART_QUESTION, RESTART_DETAIL))
        return;
    namespace ini = xodk::runtime::files::ini;
    ini::Document settings;
    ini::Result loaded = ini::Document::LoadFile(console_status::EXTENSIONS_SETTINGS_PATH, &settings);
    if (loaded != ini::Result::SUCCESS && loaded != ini::Result::FILE_NOT_FOUND) {
        Log(LogKind::FAILURE, "extensions: %s could not be read: %s", console_status::EXTENSIONS_SETTINGS_PATH, ini::DescribeResult(loaded));
        Notify(view, "Not saved", "oxos_extensions.ini could not be read.");
        return;
    }
    for (const extensions::Extension &extension : list) {
        bool on = screen::IsWantedOn(view, extension);
        if (!extensions::CanSwitch(extension) || on == extensions::IsEnabled(extension))
            continue;
        if (!extension_settings::SetExtensionEnabled(&settings, extension.name, FileNameOf(extension.file), on))
            Log(LogKind::FAILURE, "extensions: %s cannot be named in oxos_extensions.ini", extension.name.c_str());
        else
            Log(LogKind::INFO, "%s %s", on ? "enabling" : "disabling", extension.name.c_str());
    }
    ini::Result saved = settings.SaveFile(console_status::EXTENSIONS_SETTINGS_PATH);
    if (saved != ini::Result::SUCCESS) {
        Log(LogKind::FAILURE, "extensions: %s could not be written: %s", console_status::EXTENSIONS_SETTINGS_PATH, ini::DescribeResult(saved));
        Notify(view, "Not saved", "oxos_extensions.ini could not be written.");
        return;
    }
    Log(LogKind::SUCCESS, "extensions saved");
    RestartDash(view, "the extensions changed");
}

// Selects an extension's row (or, one past the list, the buttons), highlighting its radio button that is on.
void SelectExtension(screen::View &view, const std::vector<extensions::Extension> &list, int row)
{
    view.extensionSelected = row;
    view.extensionColumn = screen::FIRST_COLUMN;
    if (row < static_cast<int>(list.size()) && !screen::IsWantedOn(view, list[static_cast<size_t>(row)]))
        view.extensionColumn = screen::SECOND_COLUMN;
}

void PressOnExtensions(screen::View &view, Button button)
{
    std::vector<extensions::Extension> list = console_status::Get().extensions;
    int count = static_cast<int>(list.size());
    if (count == 0)
        return;
    bool pending = screen::HasExtensionChanges(view, list);
    int last = pending ? count : count - 1;
    int row = std::clamp(view.extensionSelected, 0, std::max(0, last));
    bool onButtons = pending && row == count;
    bool usable = onButtons || (row < count && extensions::CanSwitch(list[static_cast<size_t>(row)]));
    if (button == Button::DPAD_UP) {
        SelectExtension(view, list, std::max(0, row - 1));
    } else if (button == Button::DPAD_DOWN) {
        SelectExtension(view, list, std::min(last, row + 1));
    } else if (button == Button::DPAD_LEFT && usable) {
        view.extensionColumn = screen::FIRST_COLUMN;
    } else if (button == Button::DPAD_RIGHT && usable) {
        view.extensionColumn = screen::SECOND_COLUMN;
    } else if (button == Button::A && onButtons && view.extensionColumn == screen::FIRST_COLUMN) {
        ApplyExtensions(view, list);
    } else if (button == Button::A && onButtons) {
        view.extensionChoices.clear();
        SelectExtension(view, list, std::min(row, count - 1));
    } else if (button == Button::A && usable) {
        view.extensionChoices[list[static_cast<size_t>(row)].name] = view.extensionColumn == screen::FIRST_COLUMN;
    }
}

void PressOnExit(screen::View &view, Button button)
{
    std::vector<screen::ExitAction> actions = screen::ListExitActions(view);
    int count = static_cast<int>(actions.size());
    if (button == Button::DPAD_UP) {
        view.exitSelected = std::max(0, view.exitSelected - 1);
    } else if (button == Button::DPAD_DOWN) {
        view.exitSelected = std::min(count - 1, view.exitSelected + 1);
    } else if (button == Button::A) {
        screen::ExitAction action = actions[static_cast<size_t>(std::clamp(view.exitSelected, 0, count - 1))];
        if (action == screen::ExitAction::BOOT_MANAGER)
            Launch(view, screen::BOOT_MANAGER_PATH, "OXOS Boot Manager", false, true);
        else if (action == screen::ExitAction::DASHBOARD && Confirm(view, "Leave for the dashboard?"))
            GoToDashboard();
        else if (action == screen::ExitAction::REBOOT && Confirm(view, "Reboot the console?"))
            xodk::title::Reboot();
        else if (action == screen::ExitAction::POWER_OFF && Confirm(view, "Switch the console off?"))
            xodk::title::PowerOff();
    }
}

// --- The disc in the drive

// What the drive holds, kept by WatchDisc.
std::atomic<xodk::title::DiscState> discState = xodk::title::DiscState::NO_DISC;

// Keeps discState, on a thread of its own (a check waits for the drive): the disc is checked at the start and again
// when the tray changes. An empty or unready drive is checked again every few seconds too, as those answers read no
// disc; a disc that failed to read is not read again until the tray changes.
void WatchDisc()
{
    constexpr auto CHECK_INTERVAL = std::chrono::seconds(2);
    uint32_t trayChanges = xodk::title::GetTrayChangeCount();
    xodk::title::DiscState last = xodk::title::CheckDisc();
    discState = last;
    Log(LogKind::INFO, "Disc: %s", xodk::title::DescribeDiscState(last));
    for (;;) {
        std::this_thread::sleep_for(CHECK_INTERVAL);
        uint32_t changes = xodk::title::GetTrayChangeCount();
        bool emptyOrUnready = last == xodk::title::DiscState::NO_DISC || last == xodk::title::DiscState::NOT_READY;
        if (changes == trayChanges && !emptyOrUnready)
            continue;
        trayChanges = changes;
        xodk::title::DiscState state = xodk::title::CheckDisc();
        if (state == last)
            continue;
        last = state;
        discState = state;
        Log(LogKind::INFO, "Disc: %s", xodk::title::DescribeDiscState(state));
    }
}

// START: checks the disc in the drive (the screen keeps drawing meanwhile) and starts its title, or shows why it cannot.
void LaunchFromDrive(screen::View &view)
{
    std::atomic<bool> done = false;
    xodk::title::DiscState state = xodk::title::DiscState::UNREADABLE;
    std::thread reader([&done, &state] {
        state = xodk::title::CheckDisc();
        done = true;
    });
    view.question = "Loading disc";
    view.questionIsWait = true;
    while (!done) {
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    reader.join();
    view.question.clear();
    view.questionIsWait = false;
    Log(state == xodk::title::DiscState::TITLE ? LogKind::INFO : LogKind::FAILURE, "START: %s", xodk::title::DescribeDiscState(state));
    switch (state) {
    case xodk::title::DiscState::TITLE:
        PrepareLaunch(view, "\\Device\\CdRom0\\default.xbe", "the disc");
        xodk::title::LaunchDisc();
    case xodk::title::DiscState::DVD_MOVIE:
    case xodk::title::DiscState::UNKNOWN_DISC:
        Notify(view, "No title on this disc");
        break;
    case xodk::title::DiscState::NO_DISC:
        Notify(view, "No disc");
        break;
    case xodk::title::DiscState::NOT_READY:
        Notify(view, "The drive is not ready");
        break;
    case xodk::title::DiscState::UNREADABLE:
        Notify(view, "The disc cannot be read");
        break;
    case xodk::title::DiscState::READ_ERROR:
        // OXOS's DVD driver shows its own notice for a read that failed after its retries.
        if (!console_status::Get().oxosKernel)
            Notify(view, "The disc cannot be read");
        break;
    }
}

void PressButton(screen::View &view, Button button)
{
    // While an address is typed, every button is the keyboard's (B or BACK cancels it, START enters it).
    if (view.tab == screen::Tab::ADDRESS && view.address.editing) {
        PressOnAddress(view, button);
        return;
    }
    if (button == Button::BACK) {
        Log(LogKind::INFO, "BACK: reboot");
        xodk::title::Reboot();
    }
    if (button == Button::START) {
        // Only while a title's disc is in the drive, as the hint says.
        if (!view.address.editing && !view.confirmingDelete && discState == xodk::title::DiscState::TITLE)
            LaunchFromDrive(view);
        return;
    }
    switch (view.tab) {
    case screen::Tab::TITLES:
        PressOnTitles(view, button);
        break;
    case screen::Tab::LIVE:
        PressOnLive(view, button);
        break;
    case screen::Tab::ADDRESS:
        PressOnAddress(view, button);
        break;
    case screen::Tab::EXTENSIONS:
        PressOnExtensions(view, button);
        break;
    case screen::Tab::LOG:
        PressOnLog(view, button);
        break;
    case screen::Tab::EXIT:
        PressOnExit(view, button);
        break;
    }
}

// The triggers switch tabs, once per pull; while an address is typed they move its caret.
void PullTrigger(screen::View &view, Button trigger)
{
    bool left = trigger == Button::LEFT_TRIGGER;
    if (view.tab == screen::Tab::ADDRESS && view.address.editing) {
        PressOnAddress(view, trigger);
        return;
    }
    if (!view.confirmingDelete) {
        int tab = (static_cast<int>(view.tab) + (left ? screen::TAB_COUNT - 1 : 1)) % screen::TAB_COUNT;
        view.tab = static_cast<screen::Tab>(tab);
        // Both tabs show the console's network settings: read again as either opens.
        if (view.tab == screen::Tab::ADDRESS || view.tab == screen::Tab::LIVE)
            LoadAddresses(view.address);
        if (view.tab == screen::Tab::LIVE)
            OpenLiveTab(view);
    }
}

// Whether a held direction repeats (the SDK's repeat, ui::Open): up and down in every list, and every direction on the
// keyboard while an address is typed.
bool RepeatsHere(const screen::View &view, Button button)
{
    if (view.tab == screen::Tab::ADDRESS && view.address.editing)
        return true;
    return button == Button::DPAD_UP || button == Button::DPAD_DOWN;
}

// --- Transfer speeds

// One direction's speed from the bytes moved since the last sample, averaged with the seconds before so the time left
// does not jump.
struct SpeedMeter {
    uint64_t lastMoved = 0;
    double smoothed = 0;
    TransferTotals totals{};  // kept, so a sample copies the newest file's name into the same strings

    // Writes the direction's transfers as the screen shows them into view.
    void Sample(bool upload, uint64_t elapsedMs, screen::TransferView &view)
    {
        ReadTransferTotals(upload, totals);
        double perSecond = static_cast<double>(totals.movedBytes - lastMoved) * 1000.0 / static_cast<double>(std::max<uint64_t>(1, elapsedMs));
        lastMoved = totals.movedBytes;
        if (totals.running <= 0)
            smoothed = 0;
        else
            smoothed = smoothed > 0 ? (smoothed * 3 + perSecond) / 4 : perSecond;
        view.running = totals.running;
        view.bytesPerSecond = smoothed;
        view.done = totals.knownDone;
        view.total = totals.knownTotal;
        view.name.assign(totals.lastName);
    }
};

}  // namespace

int main()
{
    gamepad::Start();
    file_system::MountDrives();
    Log(LogKind::INFO, "XODK Dash %s (%s)", VERSION, GetBuildTime());
    ReportFailedLaunch();
    const settings::DashSettings dashSettings = settings::Get();
    for (const std::string &folder : dashSettings.titleFolders)
        Log(LogKind::INFO, "title folder %s%s", folder.c_str(), dashSettings.IsDeployFolder(folder) ? " (deploy target)" : "");
    console_status::Refresh();
    ftp::Start();
    if (!screen::Open())
        Log(LogKind::FAILURE, "no screen (the debug output says why)");

    screen::View view;
    // OXOS's Boot Manager is offered on the EXIT tab when the kernel is OXOS's and the Boot Manager is on C:.
    struct stat bootManager {};
    view.bootManager = console_status::Get().oxosKernel && stat(screen::BOOT_MANAGER_PATH, &bootManager) == 0;
    // The TITLES tree opens on the deploy folder, as VS Code's does.
    view.openFolders.insert(screen::TitleNodeKey(dashSettings.devFolder));
    RefreshTitles(view);
    LoadAddresses(view.address);
    LogLiveService(view.address.saved);
    std::thread(WatchDisc).detach();
    console_status::StartRefreshing();
    SpeedMeter uploads;
    SpeedMeter downloads;
    uint64_t lastSpeed = Ticks();
    uint32_t statusRevision = console_status::GetRevision();
    uint64_t filesChangedAt = 0;
    uint64_t lastFrame = 0;
    bool liveWasAvailable = true;  // the XBOX LIVE tab could be used at the last frame (screen::GetLiveAvailability)
    for (;;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            bool trigger = event.button == Button::LEFT_TRIGGER || event.button == Button::RIGHT_TRIGGER;
            if (trigger) {
                if (event.pressed)
                    PullTrigger(view, event.button);
            } else if (event.pressed && (!event.repeat || RepeatsHere(view, event.button))) {
                PressButton(view, event.button);
            }
        }
        if (std::optional<Request> request = TakeRequest())
            CarryOut(view, *request);
        uint64_t now = Ticks();
        if (now - lastSpeed >= SPEED_INTERVAL_MS) {
            uploads.Sample(true, now - lastSpeed, view.upload);
            downloads.Sample(false, now - lastSpeed, view.download);
            lastSpeed = now;
        }
        console_status::RefreshExtensions();
        // The debugger's rows of the IP ADDRESS tab follow the console's status, read again on a thread of its own.
        if (uint32_t revision = console_status::GetRevision(); revision != statusRevision) {
            statusRevision = revision;
            ShowDebuggerRows(view.address);
        }
        // The lists are read again once a client has stopped changing files for a moment, not while files move.
        if (TakeFilesChanged())
            filesChangedAt = now;
        if (filesChangedAt != 0 && now - filesChangedAt >= RESCAN_DELAY_MS && view.upload.running == 0) {
            filesChangedAt = 0;
            RefreshTitles(view);
        }
        // While files move, ten frames a second, so the dash leaves the processor to the transfers.
        bool busy = view.upload.running > 0 || view.download.running > 0;
        if (!screen::IsOpen() || (busy && now - lastFrame < BUSY_FRAME_MS)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        lastFrame = now;
        // The XBOX LIVE tab comes back from a network that was down as it opens: the focus on the active service.
        bool liveAvailable = screen::GetLiveAvailability().enabled;
        if (liveAvailable && !liveWasAvailable && view.tab == screen::Tab::LIVE) {
            LoadAddresses(view.address);
            OpenLiveTab(view);
        }
        liveWasAvailable = liveAvailable;
        view.titleDisc = discState == xodk::title::DiscState::TITLE;
        screen::Draw(view);
    }
}
