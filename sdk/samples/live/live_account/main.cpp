// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// live_account: what a dashboard does for Xbox Live before a title can sign anyone in. It asks the service the console is
// set to for a registration key, registers the console with it, checks the console's own account, creates a gamertag,
// recovers one that exists, and lists and deletes the gamertags stored on the console. Each action is a page of fields
// typed on the on-screen keyboard and a request (account_requests.hpp) whose end is told in words. Live is stepped once a
// frame (live::Update) and no user is signed in. Drawn with XODK's widgets on the canvas, read with gamepad button
// events; no SDL and no OpenGL.

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <strings.h>
#include <vector>
#include <xodk.hpp>
#include "account_requests.hpp"
#include "registration_service.hpp"

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace live = xodk::live;
namespace network = xodk::network;
namespace ui = xodk::ui;
using account::Request;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float MARGIN = 24;
constexpr float PANELS_Y = 76;
constexpr float PANELS_HEIGHT = 332;
constexpr float STATUS_Y = PANELS_Y + PANELS_HEIGHT + 10;
constexpr float HINTS_Y = HEIGHT - 32;
constexpr float ACTION_HEIGHT = 32;
constexpr float GAMERTAG_HEIGHT = 24;

constexpr size_t MOST_GAMERTAG_CHARACTERS = live::GAMERTAG_BYTES - 1;
constexpr size_t MOST_VOUCHER_CHARACTERS = 25;

// The left panel's rows, in the order a new console needs them.
enum class Action : uint8_t {
    ASK_REGISTRATION_KEY,
    REGISTER_CONSOLE,
    CHECK_CONSOLE_ACCOUNT,
    CREATE_GAMERTAG,
    ASK_RECOVERY_KEY,
    RECOVER_GAMERTAG,
};
constexpr std::array<const char *, 6> ACTION_LABELS = {
    "ASK FOR A REGISTRATION KEY", "REGISTER THIS CONSOLE", "CHECK THE CONSOLE'S ACCOUNT", "CREATE A GAMERTAG", "ASK FOR A RECOVERY KEY", "RECOVER A GAMERTAG",
};

// What a row of a page is.
enum class Row : uint8_t {
    EMAIL,
    GAMERTAG,
    CHECK_GAMERTAG,
    SUGGESTION,
    REGISTRATION_KEY,
    RECOVERY_KEY,
    SEND,
};

// The dialog over the screen.
enum class Question : uint8_t {
    NONE,
    WAIT,
    OUTCOME,
    DELETE_GAMERTAG,
};

struct StoredGamertag {
    live::UserId id = 0;
    std::string name;
    std::string domain;
};

// What the screen shows. The words are made when something changes, not every frame, so that a steady frame
// allocates nothing.
struct Screen {
    bool running = true;

    // The service live_account.ini describes, and whether the console is set to it.
    account::RegistrationSettings settings;
    bool hasSettings = false;
    bool isSetToService = false;

    // The right panel.
    ui::Lamp networkLamp = ui::Lamp::OFF;
    ui::Lamp credentialsLamp = ui::Lamp::OFF;
    ui::Lamp accountLamp = ui::Lamp::OFF;
    std::vector<ui::StatusLine> networkLines;
    std::vector<ui::StatusLine> credentialsLines;
    std::vector<ui::StatusLine> accountLines;
    std::vector<StoredGamertag> gamertags;

    // Each panel's selected row, which it keeps while the other one has the focus, and the lists as they are drawn.
    int selectedAction = 0;
    int selectedGamertag = 0;
    ui::ListState actionList;
    ui::ListState gamertagList;
    bool isGamertagsFocused = false;

    // The page that is open: its rows, and the same rows as the form's fields. What was typed stays for the next page.
    bool isPageOpen = false;
    Action page = Action::ASK_REGISTRATION_KEY;
    std::vector<Row> rows;
    std::vector<ui::Field> fields;
    ui::FormState form;
    std::string pageLine;
    ui::FormLine pageLineKind = ui::FormLine::HINT;
    ui::TextBoxState email{"", 0, live::MAX_REGISTRATION_TEXT_BYTES};
    ui::TextBoxState gamertag{"", 0, MOST_GAMERTAG_CHARACTERS};
    ui::TextBoxState registrationKey{"", 0, MOST_VOUCHER_CHARACTERS};
    ui::TextBoxState recoveryKey{"", 0, MOST_VOUCHER_CHARACTERS};
    // The keys as the page shows them: all but the last characters hidden.
    ui::TextBoxState shownRegistrationKey;
    ui::TextBoxState shownRecoveryKey;
    // The names to choose from after a gamertag check: the one typed, then those the service offered in its place.
    std::vector<std::string> suggestions;
    int suggestion = 0;

    ui::KeyboardState keyboard;
    bool isTyping = false;
    std::string textBefore;

    Request request = Request::NONE;
    Question question = Question::NONE;
    ui::Dialog dialog;

    // When the service takes the next request for a registration key (ui::GetTime), and the seconds the page last said.
    float retryAt = 0;
    int shownRetrySeconds = 0;
};

// --- The console's state

void ShowLamp(std::vector<ui::StatusLine> &lines, ui::Lamp &lamp, ui::Lamp state, std::string text)
{
    lamp = state;
    lines.clear();
    lines.push_back({std::move(text), ui::GetLampTextColour(state)});
}

// Reads what the console stores: its own account and the gamertags. Reads the disk: called at the start and after a
// request or a delete, not each frame.
void ReadStoredAccounts(Screen &screen)
{
    live::ConsoleAccount console{};
    if (live::GetConsoleAccount(&console) == live::Result::SUCCESS)
        ShowLamp(screen.accountLines, screen.accountLamp, ui::Lamp::ON, std::string("STORED, FOR ") + console.domain.data());
    else
        ShowLamp(screen.accountLines, screen.accountLamp, ui::Lamp::OFF, "NONE STORED");

    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    screen.gamertags.clear();
    for (size_t index = 0; index < count; index++) {
        live::StoredUserDetails details{};
        bool isRead = live::GetStoredUserDetails(stored[index].id, &details) == live::Result::SUCCESS;
        screen.gamertags.push_back({stored[index].id, stored[index].gamertag.data(), isRead ? details.domain.data() : ""});
    }
    screen.selectedGamertag = std::clamp(screen.selectedGamertag, 0, std::max(0, static_cast<int>(count) - 1));
    if (count == 0)
        screen.isGamertagsFocused = false;
}

void Draw(Screen &screen);

// Starts the network and says which service the console is set to. The start may wait 10 seconds for an address, so the
// screen says what it waits for first.
void StartNetwork(Screen &screen)
{
    ShowLamp(screen.networkLines, screen.networkLamp, ui::Lamp::WAITING, "STARTING THE NETWORK");
    Draw(screen);
    network::InitializeResult started = network::Initialize(nullptr);
    screen.isSetToService = started == network::InitializeResult::SUCCESS && screen.hasSettings && account::IsConsoleSetToService(screen.settings);
    if (started != network::InitializeResult::SUCCESS)
        ShowLamp(screen.networkLines, screen.networkLamp, ui::Lamp::FAILED, "NO NETWORK");
    else if (screen.isSetToService)
        ShowLamp(screen.networkLines, screen.networkLamp, ui::Lamp::ON, screen.settings.name);
    else
        ShowLamp(screen.networkLines, screen.networkLamp, ui::Lamp::WAITING, screen.hasSettings ? "NOT " + screen.settings.name : "NO LIVE_ACCOUNT.INI");
}

// --- The pages

ui::TextBoxState *FindTextBox(Screen &screen, Row row)
{
    switch (row) {
    case Row::EMAIL:
        return &screen.email;
    case Row::GAMERTAG:
        return &screen.gamertag;
    case Row::REGISTRATION_KEY:
        return &screen.registrationKey;
    case Row::RECOVERY_KEY:
        return &screen.recoveryKey;
    default:
        return nullptr;
    }
}

// The pattern the service's keys have, or null for a service whose keys are not known.
const char *FindKeyPattern(const Screen &screen)
{
    return screen.isSetToService && !screen.settings.keyPattern.empty() ? screen.settings.keyPattern.c_str() : nullptr;
}

// A key for the page: stars for all but its last four characters, its separators as they are.
std::string HideKey(std::string_view key)
{
    constexpr size_t SHOWN = 4;
    std::string hidden(key);
    for (size_t index = 0; index + SHOWN < hidden.size(); index++) {
        if (hidden[index] != '-')
            hidden[index] = '*';
    }
    return hidden;
}

// The seconds until the service takes the next request for a registration key.
int CountRetrySeconds(const Screen &screen)
{
    float left = screen.retryAt - ui::GetTime();
    return left > 0 ? static_cast<int>(left) + 1 : 0;
}

// Why the page's request cannot be made yet; empty when it can.
std::string FindMissing(const Screen &screen)
{
    for (Row row : screen.rows) {
        if (row == Row::EMAIL && screen.email.text.find('@') == std::string::npos)
            return "TYPE YOUR E-MAIL ADDRESS";
        if (row == Row::GAMERTAG && screen.gamertag.text.empty())
            return "TYPE A GAMERTAG";
        // A service without a known form of keys may want none: what is missing is then the service's to say.
        if (const char *pattern = FindKeyPattern(screen)) {
            if (row == Row::REGISTRATION_KEY && screen.registrationKey.text.size() != std::string_view(pattern).size())
                return "TYPE THE REGISTRATION KEY FROM THE SERVICE'S E-MAIL";
            if (row == Row::RECOVERY_KEY && screen.recoveryKey.text.size() != std::string_view(pattern).size())
                return "TYPE THE RECOVERY KEY FROM THE SERVICE'S E-MAIL";
        }
    }
    if (int seconds = CountRetrySeconds(screen); seconds > 0 && screen.page == Action::ASK_REGISTRATION_KEY)
        return "THE SERVICE SENDS ANOTHER KEY IN " + std::to_string(seconds) + " SECONDS";
    return {};
}

// Brings the page up to date with what was typed: the keys as they show, and what is still missing.
void RefreshPage(Screen &screen)
{
    screen.shownRegistrationKey.text = HideKey(screen.registrationKey.text);
    screen.shownRecoveryKey.text = HideKey(screen.recoveryKey.text);
    screen.shownRetrySeconds = CountRetrySeconds(screen);
    screen.pageLine = FindMissing(screen);
    screen.pageLineKind = ui::FormLine::REASON;
}

void AddField(Screen &screen, Row row, ui::Field field)
{
    screen.rows.push_back(row);
    screen.fields.push_back(std::move(field));
}

// Makes the open page's rows.
void MakePage(Screen &screen)
{
    screen.rows.clear();
    screen.fields.clear();
    const ui::Field gamertag{.kind = ui::FieldKind::TEXT, .label = "GAMERTAG", .text = &screen.gamertag};
    const ui::Field registrationKey{.kind = ui::FieldKind::TEXT, .label = "REGISTRATION KEY", .text = &screen.shownRegistrationKey};
    const char *send = "ASK FOR THE KEY";
    switch (screen.page) {
    case Action::ASK_REGISTRATION_KEY:
        AddField(screen, Row::EMAIL, {.kind = ui::FieldKind::TEXT, .label = "E-MAIL", .text = &screen.email});
        break;
    case Action::REGISTER_CONSOLE:
        AddField(screen, Row::REGISTRATION_KEY, registrationKey);
        send = "REGISTER";
        break;
    case Action::CREATE_GAMERTAG:
        AddField(screen, Row::GAMERTAG, gamertag);
        AddField(screen, Row::CHECK_GAMERTAG, {.kind = ui::FieldKind::BUTTON, .label = "IS IT FREE?"});
        if (!screen.suggestions.empty())
            AddField(screen, Row::SUGGESTION,
                     {.kind = ui::FieldKind::CHOICE, .label = "SUGGESTED", .value = &screen.suggestion, .choices = screen.suggestions});
        AddField(screen, Row::REGISTRATION_KEY, registrationKey);
        send = "CREATE";
        break;
    case Action::ASK_RECOVERY_KEY:
        AddField(screen, Row::GAMERTAG, gamertag);
        break;
    case Action::RECOVER_GAMERTAG:
        AddField(screen, Row::GAMERTAG, gamertag);
        AddField(screen, Row::RECOVERY_KEY, {.kind = ui::FieldKind::TEXT, .label = "RECOVERY KEY", .text = &screen.shownRecoveryKey});
        send = "RECOVER";
        break;
    case Action::CHECK_CONSOLE_ACCOUNT:
        break;
    }
    AddField(screen, Row::SEND, {.kind = ui::FieldKind::BUTTON, .label = send});
    RefreshPage(screen);
}

void OpenPage(Screen &screen, Action action)
{
    screen.page = action;
    screen.suggestions.clear();
    screen.form = ui::FormState{};
    screen.isPageOpen = true;
    MakePage(screen);
}

void StartTyping(Screen &screen, Row row)
{
    ui::TextBoxState &box = *FindTextBox(screen, row);
    bool isKey = row == Row::REGISTRATION_KEY || row == Row::RECOVERY_KEY;
    const char *pattern = isKey ? FindKeyPattern(screen) : nullptr;
    ui::KeyboardLayout layout = row == Row::EMAIL    ? ui::KeyboardLayout::EMAIL
                                : pattern != nullptr ? ui::KeyboardLayout::NUMBER
                                : isKey              ? ui::KeyboardLayout::ALPHANUMERIC
                                                     : ui::KeyboardLayout::TEXT;
    screen.textBefore = box.text;
    box.caret = box.text.size();
    ui::OpenKeyboard(screen.keyboard, layout, row == Row::GAMERTAG && box.text.empty());
    screen.keyboard.pattern = pattern;
    screen.keyboard.title = row == Row::EMAIL              ? "E-MAIL"
                            : row == Row::GAMERTAG         ? "GAMERTAG"
                            : row == Row::REGISTRATION_KEY ? "REGISTRATION KEY"
                                                           : "RECOVERY KEY";
    screen.isTyping = true;
}

// --- Requests

void ShowNotice(Screen &screen, std::string title, std::string detail, std::string code = {})
{
    screen.dialog = ui::Dialog{};
    screen.dialog.kind = ui::DialogKind::NOTICE;
    screen.dialog.title = std::move(title);
    screen.dialog.detail = std::move(detail);
    screen.dialog.alert = std::move(code);
    screen.question = Question::OUTCOME;
}

void FinishRequest(Screen &screen, live::Result result);

// Starts a request and shows that it runs. The wait is drawn before the start, which may take seconds to find out that
// there is no network.
void BeginRequest(Screen &screen, Request request)
{
    screen.request = request;
    screen.dialog = ui::Dialog{};
    screen.dialog.kind = ui::DialogKind::WAIT;
    screen.dialog.title = account::DescribeWait(request);
    screen.dialog.sweep = true;
    screen.dialog.cancellable = true;
    screen.dialog.cancel = "CANCEL";
    screen.question = Question::WAIT;
    Draw(screen);
    account::Entry entry{screen.email.text, screen.gamertag.text, screen.registrationKey.text, screen.recoveryKey.text};
    live::Result started = account::StartRequest(request, entry, screen.settings);
    if (started != live::Result::SUCCESS)
        FinishRequest(screen, started);
}

// The service's answer to a gamertag check, on the page: the names it offers can be chosen in place of the one typed.
void ShowCheckedGamertag(Screen &screen)
{
    std::array<live::GamertagName, live::MAX_GAMERTAG_NAMES> names{};
    size_t count = live::GetGamertagNames(names);
    bool isOffered = count == 0;
    screen.suggestions = {screen.gamertag.text};
    for (size_t index = 0; index < count; index++) {
        if (strcasecmp(names[index].data(), screen.gamertag.text.c_str()) == 0)
            isOffered = true;
        else
            screen.suggestions.emplace_back(names[index].data());
    }
    if (screen.suggestions.size() == 1)
        screen.suggestions.clear();
    screen.suggestion = 0;
    MakePage(screen);
    screen.pageLine = isOffered ? screen.gamertag.text + " IS FREE" : screen.gamertag.text + " IS NOT FREE: PICK OR TYPE ANOTHER";
    screen.pageLineKind = isOffered ? ui::FormLine::HINT : ui::FormLine::REASON;
}

// A request ended, or did not start: the person is told, and the page closes when its work is done.
void FinishRequest(Screen &screen, live::Result result)
{
    Request ended = screen.request;
    screen.request = Request::NONE;
    screen.question = Question::NONE;
    bool succeeded = result == live::Result::SUCCESS;
    if (ended == Request::CHECK_GAMERTAG && succeeded) {
        ShowCheckedGamertag(screen);
        return;
    }
    // The console is known now, and the same key recovers the gamertag.
    if (ended == Request::REGISTER_FOR_RECOVERY && succeeded) {
        BeginRequest(screen, Request::RECOVER_GAMERTAG);
        return;
    }
    account::Entry entry{screen.email.text, screen.gamertag.text, screen.registrationKey.text, screen.recoveryKey.text};
    account::Outcome outcome = account::DescribeEnd(ended, result, entry, screen.isSetToService ? &screen.settings : nullptr);
    if (outcome.retrySeconds > 0)
        screen.retryAt = ui::GetTime() + static_cast<float>(outcome.retrySeconds);
    // A recovery key works once.
    if (ended == Request::RECOVER_GAMERTAG && succeeded)
        screen.recoveryKey.text.clear();
    if (succeeded)
        screen.isPageOpen = false;
    else if (screen.isPageOpen)
        RefreshPage(screen);
    ReadStoredAccounts(screen);
    ShowNotice(screen, std::move(outcome.title), std::move(outcome.detail), std::move(outcome.code));
}

// The page's button: the request it makes.
void SendPage(Screen &screen)
{
    switch (screen.page) {
    case Action::ASK_REGISTRATION_KEY:
        BeginRequest(screen, Request::ASK_REGISTRATION_KEY);
        break;
    case Action::REGISTER_CONSOLE:
        BeginRequest(screen, Request::REGISTER_CONSOLE);
        break;
    case Action::CREATE_GAMERTAG:
        BeginRequest(screen, Request::CREATE_GAMERTAG);
        break;
    case Action::ASK_RECOVERY_KEY:
        BeginRequest(screen, Request::ASK_RECOVERY_KEY);
        break;
    case Action::RECOVER_GAMERTAG:
        // A service with a registration interface has to know the console before it gives it an account: the recovery key
        // registers the console as well.
        BeginRequest(screen, screen.isSetToService ? Request::REGISTER_FOR_RECOVERY : Request::RECOVER_GAMERTAG);
        break;
    case Action::CHECK_CONSOLE_ACCOUNT:
        break;
    }
}

// One step of Live. Its events say that the request ended; the screen has one request at a time.
void StepLive(Screen &screen)
{
    static_cast<void>(live::Update());
    bool hasEnded = false;
    live::Event event;
    while (live::NextEvent(&event)) {
        hasEnded = hasEnded || event.kind == live::EventKind::REGISTRATION_REQUEST_DONE || event.kind == live::EventKind::PROFILE_REQUEST_DONE ||
                   event.kind == live::EventKind::CONSOLE_ACCOUNT_REQUEST_DONE;
    }
    if (hasEnded && screen.request != Request::NONE)
        FinishRequest(screen, account::GetRequestResult(screen.request));
    if (screen.isPageOpen && screen.shownRetrySeconds > 0 && screen.shownRetrySeconds != CountRetrySeconds(screen))
        RefreshPage(screen);
}

// --- Input

// Whether an action can be used: three of them need the registration interface of the service the console is set to.
bool IsActionUsable(const Screen &screen, Action action)
{
    bool needsInterface = action == Action::ASK_REGISTRATION_KEY || action == Action::REGISTER_CONSOLE || action == Action::ASK_RECOVERY_KEY;
    return !needsInterface || screen.isSetToService;
}

void PressAction(Screen &screen)
{
    Action action = static_cast<Action>(screen.selectedAction);
    // A cable plugged in since the start, or another service set, counts from the next action on.
    if (!network::IsStarted())
        StartNetwork(screen);
    if (!network::IsStarted())
        ShowNotice(screen, "NO NETWORK", "NO CABLE OR NO NETWORK ADDRESS. CHECK THE NETWORK SETTINGS IN THE DASHBOARD.");
    else if (!IsActionUsable(screen, action))
        ShowNotice(screen, "NOT FOR THIS SERVICE", "THE CONSOLE'S DNS SERVER IS NOT THE ONE OF THE SERVICE IN LIVE_ACCOUNT.INI.");
    else if (action == Action::CHECK_CONSOLE_ACCOUNT)
        BeginRequest(screen, Request::CHECK_CONSOLE_ACCOUNT);
    else
        OpenPage(screen, action);
}

void AskDelete(Screen &screen)
{
    const StoredGamertag &gamertag = screen.gamertags[static_cast<size_t>(screen.selectedGamertag)];
    screen.dialog = ui::Dialog{};
    screen.dialog.kind = ui::DialogKind::WARNING;
    screen.dialog.title = "DELETE " + gamertag.name + "?";
    screen.dialog.detail = "IT LEAVES THIS CONSOLE ONLY. THE SERVICE KEEPS IT, AND A RECOVERY BRINGS IT BACK.";
    screen.dialog.confirm = "DELETE";
    screen.dialog.cancel = "CANCEL";
    screen.question = Question::DELETE_GAMERTAG;
}

void DeleteGamertag(Screen &screen)
{
    live::Result deleted = live::DeleteStoredUser(screen.gamertags[static_cast<size_t>(screen.selectedGamertag)].id);
    ReadStoredAccounts(screen);
    if (deleted != live::Result::SUCCESS)
        ShowNotice(screen, "GAMERTAG NOT DELETED", ui::UpperCase(std::string(live::DescribeResult(deleted))) + ".");
}

void PressQuestion(Screen &screen, Button button)
{
    ui::DialogAnswer answer = ui::PressDialog(screen.dialog, button);
    if (answer == ui::DialogAnswer::NONE)
        return;
    Question answered = screen.question;
    screen.question = Question::NONE;
    if (answered == Question::WAIT) {
        // The service may have taken the request all the same.
        account::CancelRequest(screen.request);
        screen.request = Request::NONE;
    } else if (answered == Question::DELETE_GAMERTAG && answer == ui::DialogAnswer::CONFIRM) {
        DeleteGamertag(screen);
    }
}

void PressKeyboard(Screen &screen, Button button)
{
    ui::TextBoxState &box = *FindTextBox(screen, screen.rows[static_cast<size_t>(screen.form.selected)]);
    ui::KeyboardResult result = ui::PressKeyboard(screen.keyboard, box, button);
    if (result == ui::KeyboardResult::NONE)
        return;
    if (result == ui::KeyboardResult::CANCEL)
        box.text = screen.textBefore;
    screen.isTyping = false;
    RefreshPage(screen);
}

void PressPage(Screen &screen, Button button)
{
    if (button == Button::B || button == Button::BACK) {
        screen.isPageOpen = false;
        return;
    }
    ui::FormPress press = ui::PressForm(screen.fields, screen.form, button);
    if (press.field < 0)
        return;
    Row row = screen.rows[static_cast<size_t>(press.field)];
    if (press.result == ui::FormResult::CHANGED && row == Row::SUGGESTION) {
        screen.gamertag.text = screen.suggestions[static_cast<size_t>(screen.suggestion)];
        RefreshPage(screen);
    } else if (press.result == ui::FormResult::ACTIVATED && row == Row::CHECK_GAMERTAG) {
        if (!screen.gamertag.text.empty())
            BeginRequest(screen, Request::CHECK_GAMERTAG);
    } else if (press.result == ui::FormResult::ACTIVATED && row == Row::SEND) {
        // The page's line says what is missing.
        if (FindMissing(screen).empty())
            SendPage(screen);
    } else if (press.result == ui::FormResult::ACTIVATED) {
        StartTyping(screen, row);
    }
}

void Press(Screen &screen, Button button)
{
    if (screen.question != Question::NONE) {
        PressQuestion(screen, button);
        return;
    }
    if (screen.isTyping) {
        PressKeyboard(screen, button);
        return;
    }
    if (screen.isPageOpen) {
        PressPage(screen, button);
        return;
    }
    ui::Direction direction = ui::GetDirection(button);
    int &selected = screen.isGamertagsFocused ? screen.selectedGamertag : screen.selectedAction;
    int count = static_cast<int>(screen.isGamertagsFocused ? screen.gamertags.size() : ACTION_LABELS.size());
    if (button == Button::BACK)
        screen.running = false;
    else if (direction == ui::Direction::LEFT || direction == ui::Direction::RIGHT)
        screen.isGamertagsFocused = direction == ui::Direction::RIGHT && !screen.gamertags.empty();
    else if (direction == ui::Direction::UP || direction == ui::Direction::DOWN)
        selected = std::clamp(selected + (direction == ui::Direction::DOWN ? 1 : -1), 0, count - 1);
    else if (button == Button::A && !screen.isGamertagsFocused)
        PressAction(screen);
    else if (button == Button::X && screen.isGamertagsFocused)
        AskDelete(screen);
}

// --- The screen

void DrawActionsPanel(Screen &screen, const ui::Rect &area)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(area);
    ui::DrawPanelHeading(panel, "ACCOUNT");
    ui::Rect listArea{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    int count = static_cast<int>(ACTION_LABELS.size());
    ui::ListView list = ui::BeginList(listArea, count, ACTION_HEIGHT, screen.isGamertagsFocused ? -1 : screen.selectedAction, screen.actionList);
    for (int index = 0; index < count; index++) {
        ui::Rect row = ui::ListRow(list, index);
        bool isUsable = IsActionUsable(screen, static_cast<Action>(index));
        ui::DrawText(row.x + 22, ui::CentreIn(row, ui::GetTextHeight()), ACTION_LABELS[static_cast<size_t>(index)], isUsable ? theme.text : theme.dimText);
    }
    ui::EndList(list);
}

void DrawConsolePanel(Screen &screen, const ui::Rect &area)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(area);
    ui::DrawPanelHeading(panel, "THIS CONSOLE");
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "SERVICE", screen.networkLamp, screen.networkLines);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "CONSOLE KEYS", screen.credentialsLamp, screen.credentialsLines);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "CONSOLE ACCOUNT", screen.accountLamp, screen.accountLines);
    ui::DrawPanelSection(panel, "GAMERTAGS");
    if (screen.gamertags.empty()) {
        ui::DrawText(panel.x, panel.y, "NONE ON THIS CONSOLE", theme.dimText);
        return;
    }
    ui::Rect listArea{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    int count = static_cast<int>(screen.gamertags.size());
    ui::ListView list = ui::BeginList(listArea, count, GAMERTAG_HEIGHT, screen.isGamertagsFocused ? screen.selectedGamertag : -1, screen.gamertagList);
    for (int index = 0; index < count; index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        const StoredGamertag &gamertag = screen.gamertags[static_cast<size_t>(index)];
        ui::Rect row = ui::ListRow(list, index);
        float textY = ui::CentreIn(row, ui::GetTextHeight());
        ui::DrawText(row.x + 22, textY, gamertag.name, theme.text);
        ui::DrawText(row.x + row.w - ui::MeasureText(gamertag.domain) - 8, textY, gamertag.domain, theme.dimText);
    }
    ui::EndList(list);
}

void Draw(Screen &screen)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    static const std::string NAME = "LIVE ACCOUNT";
    ui::DrawGlowingText((WIDTH - ui::MeasureText(NAME, 3)) / 2, 20, NAME, theme.accentPale, theme.accent, 3);
    std::array<ui::Rect, 2> columns;
    static constexpr std::array<float, 2> WEIGHTS = {5, 6};
    ui::SplitColumns(ui::Rect{MARGIN, PANELS_Y, WIDTH - 2 * MARGIN, PANELS_HEIGHT}, WEIGHTS, 16, columns);
    DrawActionsPanel(screen, columns[0]);
    DrawConsolePanel(screen, columns[1]);
    if (int seconds = CountRetrySeconds(screen); seconds > 0 && !screen.isPageOpen) {
        char wait[64];
        std::snprintf(wait, sizeof(wait), "THE SERVICE SENDS ANOTHER REGISTRATION KEY IN %d SECONDS", seconds);
        ui::DrawCentredText(WIDTH / 2, STATUS_Y, wait, theme.warning);
    }

    static const std::vector<ui::Hint> ACTION_HINTS{{ui::GamepadGlyph(Button::A), "SELECT"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> GAMERTAG_HINTS{{ui::GamepadGlyph(Button::X), "DELETE FROM THIS CONSOLE"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> PAGE_HINTS{{ui::GamepadGlyph(Button::A), "TYPE OR PRESS"}, {ui::GamepadGlyph(Button::B), "CLOSE"}};
    if (screen.isPageOpen)
        ui::DrawFormPage(ACTION_LABELS[static_cast<size_t>(screen.page)], screen.fields, screen.form, screen.pageLine, screen.pageLineKind);
    const std::vector<ui::Hint> &hints = screen.isPageOpen ? PAGE_HINTS : screen.isGamertagsFocused ? GAMERTAG_HINTS : ACTION_HINTS;
    ui::DrawHints((WIDTH - ui::MeasureHints(hints)) / 2, HINTS_Y, hints);
    if (screen.isTyping)
        ui::DrawModalKeyboard(screen.keyboard, *FindTextBox(screen, screen.rows[static_cast<size_t>(screen.form.selected)]));
    if (screen.question != Question::NONE)
        ui::DrawDialog(ui::GetScreenArea(), screen.dialog);
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open(ui::PlainTheme()))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Screen screen;
    screen.hasSettings = account::LoadRegistrationSettings(&screen.settings);
    live::ConsoleCredentials credentials = live::GetConsoleCredentialsStatus().credentials;
    ShowLamp(screen.credentialsLines, screen.credentialsLamp, credentials == live::ConsoleCredentials::OK ? ui::Lamp::ON : ui::Lamp::FAILED,
             account::DescribeCredentials(credentials));
    ReadStoredAccounts(screen);
    StartNetwork(screen);
    while (screen.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(screen, event.button);
        }
        StepLive(screen);
        Draw(screen);
    }
    live::Shutdown();
    ui::Close();
    return 0;
}
