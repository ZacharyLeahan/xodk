// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// live_messages: the inbox of the stored account used last at the console's service. The left panel lists what waits for
// the user as inbox.hpp keeps it: invitations and friend requests to accept or decline, then the messages with the unread
// ones marked. The right panel shows the entry that is selected, a message's text once it is opened, and the message sent
// last with what became of it at each recipient. A message is a reply, or goes to the friends ticked on a page, and is
// typed on the on-screen keyboard. Badges show what Live's notifications say waits, and a toast what has just arrived.
// Live is stepped once a frame (live::Update). Drawn with XODK's widgets on the canvas, read with gamepad button events;
// no SDL and no OpenGL.

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <strings.h>
#include <vector>
#include <xodk.hpp>
#include "inbox.hpp"

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace live = xodk::live;
namespace ui = xodk::ui;
using gamepad::Button;
using inbox::Entry;
using inbox::EntryKind;
using inbox::PORT;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float MARGIN = 24;
constexpr float PANELS_Y = 84;
constexpr float PANELS_HEIGHT = 316;
constexpr float STATUS_Y = PANELS_Y + PANELS_HEIGHT + 12;
constexpr float HINTS_Y = HEIGHT - 32;
constexpr float TOAST_Y = 76;
constexpr float ROW_HEIGHT = 26;
constexpr float LINE_HEIGHT = 18;
constexpr float SENT_HEIGHT = 124;  // the sent message's part of the right panel
constexpr int MOST_TEXT_LINES = 7;
constexpr size_t MOST_SENT_ROWS = 4;

// What the left panel lists.
enum class Page : uint8_t {
    INBOX,
    RECIPIENTS,  // the friends, to tick those a new message goes to
};

struct Screen {
    bool running = true;
    bool hasAccount = false;
    live::StoredUser account{};
    live::SignInState state = live::SignInState::SIGNED_OUT;

    inbox::Inbox inbox;
    Page page = Page::INBOX;
    ui::ListState entryList;
    ui::ListState friendList;
    std::string heading;  // the inbox's, with the number of unread messages

    // The message being typed and who it goes to.
    bool isTyping = false;
    ui::KeyboardState keyboard;
    ui::TextBoxState draft{"", 0, live::MAX_MESSAGE_TEXT_UNITS};
    std::vector<inbox::Recipient> recipients;
    std::string draftTitle;

    bool isAskingDelete = false;
    ui::Dialog deleteDialog;
    ui::Toast toast;
};

// --- The list

const Entry *GetSelectedEntry(const Screen &screen)
{
    int selected = screen.entryList.selected;
    return selected >= 0 && selected < static_cast<int>(screen.inbox.entries.size()) ? &screen.inbox.entries[static_cast<size_t>(selected)] : nullptr;
}

// Brings the lists' selections and the heading up to date with the inbox. before is the entry that was selected: it
// stays selected when something arrives above it.
void RefreshLists(Screen &screen, const Entry &before)
{
    const std::vector<Entry> &entries = screen.inbox.entries;
    auto place = std::ranges::find_if(entries, [&before](const Entry &entry) {
        return entry.kind == before.kind && entry.user == before.user && entry.message == before.message;
    });
    int last = static_cast<int>(entries.size()) - 1;
    if (place != entries.end())
        screen.entryList.selected = static_cast<int>(place - entries.begin());
    else
        screen.entryList.selected = last < 0 ? -1 : std::clamp(screen.entryList.selected, 0, last);
    int lastFriend = static_cast<int>(screen.inbox.friends.size()) - 1;
    screen.friendList.selected = lastFriend < 0 ? -1 : std::clamp(screen.friendList.selected, 0, lastFriend);

    screen.heading = "INBOX";
    if (screen.inbox.unreadCount > 0)
        screen.heading += ": " + std::to_string(screen.inbox.unreadCount) + " UNREAD";
}

// --- Writing

// Opens the keyboard for a message to screen.recipients.
void StartTyping(Screen &screen)
{
    if (screen.recipients.size() == 1)
        screen.draftTitle = "MESSAGE TO " + screen.recipients.front().gamertag;
    else
        screen.draftTitle = "MESSAGE TO " + std::to_string(screen.recipients.size()) + " FRIENDS";
    screen.draft.text.clear();
    screen.draft.caret = 0;
    ui::OpenKeyboard(screen.keyboard, ui::KeyboardLayout::TEXT, true);
    screen.keyboard.title = screen.draftTitle.c_str();
    screen.keyboard.enterLabel = "SEND";
    screen.isTyping = true;
}

void PressKeyboard(Screen &screen, Button button)
{
    ui::KeyboardResult result = ui::PressKeyboard(screen.keyboard, screen.draft, button);
    if (result == ui::KeyboardResult::NONE)
        return;
    screen.isTyping = false;
    if (result == ui::KeyboardResult::CANCEL || screen.draft.text.empty())
        return;
    screen.page = Page::INBOX;
    inbox::SendText(screen.inbox, screen.recipients, screen.draft.text);
}

// --- Live

// Picks the account that signs in, as live_sign_in does: the one used last among those of the service the console's own
// account is for, else the one used last. False when the console stores none. Reads the disk: called once.
bool ChooseAccount(live::StoredUser *account)
{
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    if (count == 0)
        return false;
    live::ConsoleAccount console{};
    bool hasConsoleAccount = live::GetConsoleAccount(&console) == live::Result::SUCCESS && console.domain[0] != '\0';
    size_t chosen = 0;
    for (size_t index = 0; index < count && hasConsoleAccount; index++) {
        live::StoredUserDetails details{};
        if (live::GetStoredUserDetails(stored[index].id, &details) == live::Result::SUCCESS &&
            strcasecmp(details.domain.data(), console.domain.data()) == 0) {
            chosen = index;
            break;
        }
    }
    *account = stored[chosen];
    return true;
}

// Starts signing the chosen account in, and says why when it cannot start.
void StartSignIn(Screen &screen)
{
    std::string &status = screen.inbox.status;
    if (!screen.hasAccount || screen.account.requiresPasscode) {
        status = screen.hasAccount ? "THE ACCOUNT HAS A PASS CODE" : "NO ACCOUNT ON THIS CONSOLE";
        return;
    }
    live::SignInOptions options;
    options.players[PORT].user = screen.account.id;
    live::Result started = live::StartSignIn(options);
    status = started == live::Result::SUCCESS ? "SIGNING IN" : std::string("SIGN-IN NOT STARTED: ") + live::DescribeResult(started);
}

// One step of Live and what its events change on screen.
void StepLive(Screen &screen)
{
    screen.state = live::Update();
    live::Event event;
    while (live::NextEvent(&event)) {
        const Entry *selected = GetSelectedEntry(screen);
        Entry before = selected != nullptr ? *selected : Entry{};
        if (event.kind == live::EventKind::SIGNED_IN) {
            inbox::Watch(screen.inbox);
        } else if (event.kind == live::EventKind::SIGN_IN_ENDED) {
            inbox::Clear(screen.inbox);
            screen.inbox.status = std::string("SIGNED OUT: ") + live::DescribeResult(event.result);
            screen.page = Page::INBOX;
            screen.isTyping = false;
            screen.isAskingDelete = false;
        } else if (!inbox::HandleEvent(screen.inbox, event)) {
            continue;
        }
        RefreshLists(screen, before);
    }
    if (!screen.inbox.arrival.empty()) {
        ui::ShowToast(screen.toast, screen.inbox.arrival, 4);
        screen.inbox.arrival.clear();
    }
}

// --- Input

void AskDelete(Screen &screen, const Entry &entry)
{
    screen.deleteDialog = ui::Dialog{};
    screen.deleteDialog.kind = ui::DialogKind::QUESTION;
    screen.deleteDialog.title = "DELETE THE MESSAGE?";
    screen.deleteDialog.detail = "FROM " + entry.gamertag + ". THE SERVICE KEEPS NO COPY.";
    screen.deleteDialog.confirm = "DELETE";
    screen.deleteDialog.cancel = "CANCEL";
    screen.isAskingDelete = true;
}

void PressDelete(Screen &screen, Button button)
{
    ui::DialogAnswer answer = ui::PressDialog(screen.deleteDialog, button);
    if (answer == ui::DialogAnswer::NONE)
        return;
    screen.isAskingDelete = false;
    const Entry *entry = GetSelectedEntry(screen);
    if (answer == ui::DialogAnswer::CONFIRM && entry != nullptr && entry->kind == EntryKind::MESSAGE)
        inbox::DeleteMessage(screen.inbox, entry->message);
}

// A and X on the inbox: answer what waits, or open, answer and delete a message.
void ActOnEntry(Screen &screen, const Entry &selected, Button button)
{
    if (selected.kind != EntryKind::MESSAGE) {
        // The answer remakes the list the entry is in.
        Entry entry = selected;
        inbox::Answer(screen.inbox, entry, button == Button::A);
        RefreshLists(screen, entry);
    } else if (button == Button::X) {
        AskDelete(screen, selected);
    } else if (selected.message != screen.inbox.openMessage) {
        inbox::OpenMessage(screen.inbox, selected);
    } else {
        screen.recipients = {{selected.user, selected.gamertag, true}};
        StartTyping(screen);
    }
}

void OpenRecipients(Screen &screen)
{
    for (inbox::Recipient &recipient : screen.inbox.friends)
        recipient.isChosen = false;
    screen.page = Page::RECIPIENTS;
}

void PressInbox(Screen &screen, Button button)
{
    ui::Direction direction = ui::GetDirection(button);
    int last = static_cast<int>(screen.inbox.entries.size()) - 1;
    if ((direction == ui::Direction::UP || direction == ui::Direction::DOWN) && last >= 0)
        screen.entryList.selected = std::clamp(screen.entryList.selected + (direction == ui::Direction::DOWN ? 1 : -1), 0, last);
    const Entry *entry = GetSelectedEntry(screen);
    // The player has the invitation selected and so has seen it: it is not news any more.
    if (entry != nullptr && entry->kind == EntryKind::INVITE)
        live::AcknowledgeNewInvite(PORT);
    if (button == Button::Y)
        OpenRecipients(screen);
    else if ((button == Button::A || button == Button::X) && entry != nullptr)
        ActOnEntry(screen, *entry, button);
}

void PressRecipients(Screen &screen, Button button)
{
    std::vector<inbox::Recipient> &friends = screen.inbox.friends;
    ui::Direction direction = ui::GetDirection(button);
    int last = static_cast<int>(friends.size()) - 1;
    if (button == Button::B) {
        screen.page = Page::INBOX;
    } else if (last < 0) {
        return;
    } else if (direction == ui::Direction::UP || direction == ui::Direction::DOWN) {
        screen.friendList.selected = std::clamp(screen.friendList.selected + (direction == ui::Direction::DOWN ? 1 : -1), 0, last);
    } else if (button == Button::A) {
        inbox::Recipient &recipient = friends[static_cast<size_t>(screen.friendList.selected)];
        recipient.isChosen = !recipient.isChosen;
    } else if (button == Button::START) {
        screen.recipients.clear();
        std::ranges::copy_if(friends, std::back_inserter(screen.recipients), &inbox::Recipient::isChosen);
        if (!screen.recipients.empty())
            StartTyping(screen);
    }
}

void Press(Screen &screen, Button button)
{
    if (screen.isTyping) {
        PressKeyboard(screen, button);
    } else if (screen.isAskingDelete) {
        PressDelete(screen, button);
    } else if (button == Button::BACK) {
        screen.running = false;
    } else if (screen.state != live::SignInState::SIGNED_IN) {
        if (button == Button::A && screen.state != live::SignInState::SIGNING_IN)
            StartSignIn(screen);
    } else if (screen.page == Page::RECIPIENTS) {
        PressRecipients(screen, button);
    } else {
        PressInbox(screen, button);
    }
}

// --- The screen

// A title ID as it is written: two letters and a number, XK-120.
void FormatTitleId(uint32_t titleId, std::array<char, 16> &text)
{
    std::snprintf(text.data(), text.size(), "%c%c-%03u", static_cast<char>(titleId >> 24), static_cast<char>(titleId >> 16 & 0xFF),
                  static_cast<unsigned>(titleId & 0xFFFF));
}

void DrawInboxPanel(Screen &screen, const ui::Rect &area)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(area);
    ui::DrawPanelHeading(panel, screen.heading);
    const std::vector<Entry> &entries = screen.inbox.entries;
    if (entries.empty()) {
        ui::DrawText(panel.x, panel.y, screen.state == live::SignInState::SIGNED_IN ? "NOTHING HERE YET" : "NOT SIGNED IN", theme.dimText);
        return;
    }
    ui::Rect listArea{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    ui::ListView list = ui::BeginList(listArea, static_cast<int>(entries.size()), ROW_HEIGHT, screen.entryList.selected, screen.entryList);
    for (int index = 0; index < static_cast<int>(entries.size()); index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        const Entry &entry = entries[static_cast<size_t>(index)];
        ui::Rect row = ui::ListRow(list, index);
        float textY = ui::CentreIn(row, ui::GetTextHeight());
        bool needsAnswer = entry.kind != EntryKind::MESSAGE;
        // An unread message has a dot before its sender's name.
        if (entry.isUnread)
            ui::FillCircle(row.x + 24, row.y + row.h / 2, 3, theme.warning);
        ui::DrawTextAsWritten(row.x + 34, textY, entry.gamertag, entry.isUnread ? theme.text : theme.dimText);
        ui::DrawText(row.x + row.w - ui::MeasureText(entry.detail) - 8, textY, entry.detail, needsAnswer ? theme.warning : theme.dimText);
    }
    ui::EndList(list);
}

void DrawRecipientsPanel(Screen &screen, const ui::Rect &area)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(area);
    ui::DrawPanelHeading(panel, "SEND A MESSAGE TO");
    const std::vector<inbox::Recipient> &friends = screen.inbox.friends;
    if (friends.empty()) {
        ui::DrawText(panel.x, panel.y, "NO FRIENDS YET", theme.dimText);
        return;
    }
    ui::Rect listArea{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    ui::ListView list = ui::BeginList(listArea, static_cast<int>(friends.size()), ROW_HEIGHT, screen.friendList.selected, screen.friendList);
    for (int index = 0; index < static_cast<int>(friends.size()); index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        const inbox::Recipient &recipient = friends[static_cast<size_t>(index)];
        ui::Rect row = ui::ListRow(list, index);
        ui::AsWrittenScope asWritten;
        ui::DrawCheckBox(row.x + 22, ui::CentreIn(row, ui::GetTextHeight()), recipient.gamertag, recipient.isChosen, false);
    }
    ui::EndList(list);
}

// The selected entry: who sent it, when and from which title, and a message's text once it is open.
void DrawEntry(const Screen &screen, ui::Panel &panel)
{
    const ui::Theme &theme = ui::GetTheme();
    const Entry *entry = GetSelectedEntry(screen);
    if (entry == nullptr)
        return;
    ui::DrawTextAsWritten(panel.x, panel.y, entry->gamertag, theme.accentPale);
    ui::DrawText(panel.x + panel.width - ui::MeasureText(entry->when), panel.y, entry->when, theme.dimText);
    panel.y += LINE_HEIGHT;
    bool isMessage = entry->kind == EntryKind::MESSAGE;
    if (!isMessage) {
        ui::DrawText(panel.x, panel.y, entry->detail, theme.text);
        panel.y += LINE_HEIGHT;
    }
    if (entry->titleId != 0) {
        std::array<char, 16> title;
        FormatTitleId(entry->titleId, title);
        const char *label = isMessage ? "SENT FROM " : "TO PLAY ";
        ui::DrawText(panel.x, panel.y, label, theme.dimText);
        ui::DrawText(panel.x + ui::MeasureText(label), panel.y, title.data(), theme.dimText);
    }
    if (!isMessage)
        return;
    panel.y += LINE_HEIGHT + 6;
    if (entry->message != screen.inbox.openMessage) {
        ui::DrawText(panel.x, panel.y, entry->hasText ? "PRESS A TO READ IT" : entry->detail.c_str(), theme.dimText);
        return;
    }
    if (!screen.inbox.isTextLoaded) {
        ui::DrawText(panel.x, panel.y, entry->hasText ? "READING" : entry->detail.c_str(), theme.dimText);
        return;
    }
    ui::AsWrittenScope asWritten;
    ui::DrawFittedText(panel.x, panel.y, ui::FitText(screen.inbox.text, panel.width, 1, 1, MOST_TEXT_LINES), theme.text);
}

const char *DescribeDelivery(live::Result result)
{
    if (result == live::Result::RUNNING)
        return "SENDING";
    return result == live::Result::SUCCESS ? "DELIVERED" : result == live::Result::SERVICE_FAILED ? "REFUSED" : "NOT SENT";
}

// The message sent last and what became of it at each recipient.
void DrawSent(const Screen &screen, ui::Panel &panel)
{
    const ui::Theme &theme = ui::GetTheme();
    const std::vector<inbox::Delivery> &deliveries = screen.inbox.deliveries;
    ui::DrawPanelSection(panel, "SENT LAST");
    if (deliveries.empty()) {
        ui::DrawText(panel.x, panel.y, "NOTHING YET", theme.dimText);
        return;
    }
    {
        ui::AsWrittenScope asWritten;
        ui::DrawFittedText(panel.x, panel.y, ui::FitText(screen.inbox.sentText, panel.width), theme.text);
    }
    panel.y += LINE_HEIGHT;
    for (size_t index = 0; index < std::min(deliveries.size(), MOST_SENT_ROWS); index++) {
        const inbox::Delivery &delivery = deliveries[index];
        const char *result = DescribeDelivery(delivery.result);
        bool hasFailed = delivery.result != live::Result::SUCCESS && delivery.result != live::Result::RUNNING;
        ui::DrawTextAsWritten(panel.x, panel.y, delivery.gamertag, theme.dimText);
        ui::DrawText(panel.x + panel.width - ui::MeasureText(result), panel.y, result, hasFailed ? theme.warning : theme.dimText);
        panel.y += LINE_HEIGHT;
    }
}

// What the service says waits for the user, whether the lists are watched or not.
void DrawNotifications()
{
    const ui::Theme &theme = ui::GetTheme();
    uint32_t notifications = live::GetNotifications(PORT);
    float right = WIDTH - MARGIN;
    if ((notifications & live::NOTIFICATION_FRIEND_REQUEST) != 0) {
        right -= ui::MeasureBadge("FRIEND REQUEST");
        ui::DrawBadge(right, 32, "FRIEND REQUEST", theme.accent);
        right -= 8;
    }
    if ((notifications & live::NOTIFICATION_INVITE) != 0) {
        bool isNew = (notifications & live::NOTIFICATION_NEW_INVITE) != 0;
        const char *label = isNew ? "NEW INVITATION" : "INVITATION";
        ui::DrawBadge(right - ui::MeasureBadge(label), 32, label, isNew ? theme.warning : theme.accent);
    }
}

const std::vector<ui::Hint> &ChooseHints(const Screen &screen)
{
    static const std::vector<ui::Hint> IDLE{{ui::GamepadGlyph(Button::A), "SIGN IN"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> EMPTY{{ui::GamepadGlyph(Button::Y), "WRITE"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> WAITING{{ui::GamepadGlyph(Button::A), "ACCEPT"},
                                               {ui::GamepadGlyph(Button::X), "DECLINE"},
                                               {ui::GamepadGlyph(Button::Y), "WRITE"},
                                               {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> CLOSED{{ui::GamepadGlyph(Button::A), "READ"},
                                              {ui::GamepadGlyph(Button::X), "DELETE"},
                                              {ui::GamepadGlyph(Button::Y), "WRITE"},
                                              {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> OPEN{{ui::GamepadGlyph(Button::A), "REPLY"},
                                            {ui::GamepadGlyph(Button::X), "DELETE"},
                                            {ui::GamepadGlyph(Button::Y), "WRITE"},
                                            {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> RECIPIENTS{
        {ui::GamepadGlyph(Button::A), "TICK"}, {ui::PillGlyph("START"), "WRITE"}, {ui::GamepadGlyph(Button::B), "CANCEL"}};
    const Entry *entry = GetSelectedEntry(screen);
    if (screen.state != live::SignInState::SIGNED_IN)
        return IDLE;
    if (screen.page == Page::RECIPIENTS)
        return RECIPIENTS;
    if (entry == nullptr)
        return EMPTY;
    if (entry->kind != EntryKind::MESSAGE)
        return WAITING;
    return entry->message == screen.inbox.openMessage ? OPEN : CLOSED;
}

void Draw(Screen &screen)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    static const std::string NAME = "LIVE MESSAGES";
    ui::DrawGlowingText((WIDTH - ui::MeasureText(NAME, 3)) / 2, 28, NAME, theme.accentPale, theme.accent, 3);
    DrawNotifications();
    std::array<ui::Rect, 2> columns;
    static constexpr std::array<float, 2> WEIGHTS = {1, 1};
    ui::SplitColumns(ui::Rect{MARGIN, PANELS_Y, WIDTH - 2 * MARGIN, PANELS_HEIGHT}, WEIGHTS, 16, columns);
    if (screen.page == Page::RECIPIENTS)
        DrawRecipientsPanel(screen, columns[0]);
    else
        DrawInboxPanel(screen, columns[0]);
    ui::Panel panel = ui::DrawPanel(columns[1]);
    ui::DrawPanelHeading(panel, "SELECTED");
    DrawEntry(screen, panel);
    panel.y = panel.bottom - SENT_HEIGHT;
    DrawSent(screen, panel);
    const ui::FittedText &status = ui::FitText(screen.inbox.status, WIDTH - 2 * MARGIN);
    ui::DrawFittedTextCentred(WIDTH / 2, STATUS_Y, status, theme.accentPale);
    const std::vector<ui::Hint> &hints = ChooseHints(screen);
    ui::DrawHints((WIDTH - ui::MeasureHints(hints)) / 2, HINTS_Y, hints);
    if (screen.isTyping)
        ui::DrawModalKeyboard(screen.keyboard, screen.draft);
    if (screen.isAskingDelete)
        ui::DrawDialog(ui::GetScreenArea(), screen.deleteDialog);
    ui::DrawToast(screen.toast, WIDTH / 2, TOAST_Y);
    ui::EndFrame();
}

}  // namespace

int main()
{
    // Every word in capitals, the results Live describes in lower case included; gamertags and messages are drawn as
    // written.
    ui::Theme theme = ui::PlainTheme();
    theme.capitals = true;
    if (!ui::Open(theme))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Screen screen;
    screen.heading = "INBOX";
    screen.hasAccount = ChooseAccount(&screen.account);
    // The first frame goes up before the network starts, which the sign-in's start waits for.
    Draw(screen);
    StartSignIn(screen);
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
