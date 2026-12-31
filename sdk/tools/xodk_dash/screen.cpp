// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The dash's screen (screen.hpp), built with XODK's widgets (<xodk/ui/ui.hpp>) in the dash's own theme (DashTheme): flat
// surfaces in one green on a plain dark background, with one-unit edges and no glows, gradients or shadows, in Vegur
// Regular (the SDK's share/fonts/vegur_regular.otf, CC0-1.0) loaded at the three sizes the screen draws. The dash draws
// its own logo (xodk_dash_logo.svg, drawn into PNG files at both screen sizes by make dash_logo) and its launch fade;
// the panels, tabs, tree, buttons, hints, lamps, radio buttons, choices and dialogs are the SDK's.

#include "screen.hpp"

#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <span>
#include <xodk.hpp>
#include "activity.hpp"
#include "console_status.hpp"
#include "dash_settings.hpp"
#include "debugger_line.hpp"
#include "extension_text.hpp"
#include "ftp_server.hpp"

namespace dash::screen {

namespace {

namespace canvas = xodk::graphics::canvas;
namespace ui = xodk::ui;
using ui::Blend;
using ui::Colour;
using ui::Lamp;
using ui::Rect;
using Clock = std::chrono::steady_clock;
using xodk::input::gamepad::Button;

// The logo drawn at 480p's and 720p's sizes (xodk_dash_logo.svg, make dash_logo), built into the XBE.
constexpr unsigned char LOGO_480[] = {
#embed "xodk_dash_logo_480.png"
};
constexpr unsigned char LOGO_720[] = {
#embed "xodk_dash_logo_720.png"
};

// Vegur Regular (the Makefile names the SDK's share/fonts as an embed folder), built into the XBE: the dash is one file.
constexpr unsigned char FONT_FILE[] = {
#embed <vegur_regular.otf>
};

// --- The canvas

constexpr float HEIGHT = 480;
constexpr float LOGO_WIDTH = 640;
constexpr float LOGO_HEIGHT = 104;
// The rules beside the banner, in the logo's units: from the logo's edge to just before each diamond.
constexpr float RULE_Y = 82.2f;
constexpr float RULE_OUTER = 25.45f;
constexpr float RULE_LEFT_END = 137.53f;
constexpr float RULE_RIGHT_START = 502.48f;
// The screen's edge to the panels, and the space between two panels and between the panels and the legend under them.
constexpr float MARGIN = 8;
constexpr float PANEL_GAP = 6;
// The address panel under the logo's banner, across the screen: its top, and the room above and below its two lines.
// The console card and the tabs stand under it (State::tabsY), down to the legend (State::panelBottom, hintsY).
constexpr float ADDRESS_PANEL_Y = 104;
constexpr float ADDRESS_PANEL_PADDING = 4;
constexpr float ROW_H = 24;
// The heights the three fonts are loaded at, in units: the text, the buttons and the addresses being set, and the
// menu, the dialogs' titles and the addresses under the logo.
constexpr float TEXT_FONT_HEIGHT = 11;
// The console card's lines are a text height and CARD_LINE_GAP apart, its blocks CARD_BLOCK_GAP; a tree's row is its
// text and TREE_ROW_ROOM.
constexpr float CARD_LINE_GAP = 1;
constexpr float CARD_BLOCK_GAP = 5;
constexpr float TREE_ROW_ROOM = 3;
constexpr float MEDIUM_FONT_HEIGHT = 14;
constexpr float LARGE_FONT_HEIGHT = 18;
// The space added after each letter, in units (a whole pixel at 480 and at 720 lines): Vegur's capitals stand with no
// pixel between F and T, and its T reaches into a T or an A after it, and the dash's text is mostly capitals.
constexpr float LETTER_SPACING = 0.7f;

struct State {
    bool open = false;
    canvas::Texture *logo = nullptr;
    titles::PictureSlots pictureSlots;             // which titles' pictures the screen holds
    // Their textures, by slot. A slot that was freed keeps its texture, which the next picture of the same size is
    // written into (canvas::UpdateTexture): scrolling then makes and frees no GPU memory, and allocates nothing for it.
    canvas::Texture *pictureTextures[titles::MAX_TITLE_PICTURES] = {};
    float width = 640;          // the canvas: 640 or 854
    float tabsY = 160;          // the top of the tabs and of the console card, under the address panel
    float panelBottom = 448;    // their bottom
    float hintsY = 454;         // the legend's top
    // The fonts beside the theme's: none while the font could not be loaded (the built-in font is then stretched).
    std::optional<ui::Font> mediumFont;
    std::optional<ui::Font> largeFont;
    Tab lastTab = Tab::TITLES;
    float tabSince = 0;         // when the tab shown last changed
    bool wasLaunching = false;
    float launchingSince = 0;   // when the launch's animation started
    ui::TabsState tabs;
    ui::ListState titles;       // the TITLES tree's scroll and selection bar
    ui::ListState extensions;   // the EXTENSIONS list's
    ui::ListState liveServices; // the XBOX LIVE services list's
    ui::ListState liveProfiles; // the XBOX LIVE profiles list's
    ui::ListState liveFriends;  // the profile dialog's friends list's
    ui::ListState liveInbox;    // its INBOX tab's
    ui::ListState liveChat;     // the chat's
    ui::ListState liveRecipients;  // the friends a message is written to
    ui::TabsState friendsTabs;  // the profile dialog's FRIENDS and INBOX
    ui::FormState page;         // a form page's selection and scroll (View::page)
    xodk::network::InterfaceAddresses addresses{};  // NetworkAddresses' last reading
    Clock::time_point addressesReadAt{};            // and when it was read
    size_t logLinesShown = 20;
};

State state;

// --- The dash's theme

// One green in four shades, off-white and grey text, and the flat surfaces' fills and edge.
const Colour GREEN = ui::MakeColour(0x459936);
const Colour QUIET_GREEN = ui::FadeColour(GREEN, 0.8f);  // the activity log's times
const Colour LIGHT_GREEN = ui::MakeColour(0x8BD97E);
const Colour PALE_GREEN = ui::MakeColour(0xD2F0CD);
const Colour DARK_GREEN = ui::MakeColour(0x2E6A22);
const Colour TEXT = ui::MakeColour(0xF5F5F5);
const Colour DIM_TEXT = ui::MakeColour(0xA8B0B8);
const Colour AMBER = ui::MakeColour(0xF1B33C);
const Colour RED = ui::MakeColour(0xFF6A5C);
const Colour BACKGROUND = ui::MakeColour(0x0F1A12);
const Colour PANEL_FILL = ui::MakeColour(0x1A241C);         // panels and dialogs
const Colour PANEL_EDGE = ui::MakeColour(0x34423A);         // their edges, and those of unlit controls
const Colour CONTROL_FILL = ui::MakeColour(0x162218);       // unlit buttons, keys, pills and bars
const Colour TAB_FILL = ui::MakeColour(0x2A322C);           // a tab that is not selected
const Colour SELECTED_TAB_FILL = ui::MakeColour(0x566358);  // the selected tab
const Colour SELECTION_FILL = ui::MakeColour(0x283C2A);     // a list's selected row
constexpr float SELECTION_MARK_WIDTH = 3;                   // the accent bar at the selected row's left

// The widgets' surfaces drawn flat (Theme::drawSurface): one fill, an edge one unit wide, the accent for what is lit;
// tabs as plates, the selected one lighter; the selected row as a fill with an accent bar at its left.
bool DrawFlatSurface(const Rect *rect, float radius, ui::Surface surface, ui::SurfaceState state, void *)
{
    bool lit = state == ui::SurfaceState::LIT || state == ui::SurfaceState::FOCUSED_LIT;
    bool focused = state == ui::SurfaceState::FOCUSED_NORMAL || state == ui::SurfaceState::FOCUSED_LIT;
    switch (surface) {
    case ui::Surface::PANEL:
        ui::FillRounded(*rect, radius, PANEL_FILL, PANEL_FILL);
        ui::StrokeRounded(*rect, radius, 1, PANEL_EDGE);
        return true;
    case ui::Surface::DIALOG:
        ui::FillRounded(*rect, radius, PANEL_FILL, PANEL_FILL);
        ui::StrokeRounded(*rect, radius, 1, GREEN);
        return true;
    case ui::Surface::TAB: {
        // A unit clear of the tab beside it and of the panel's edge under it.
        Colour plate = lit ? SELECTED_TAB_FILL : TAB_FILL;
        ui::FillRoundedTop(Rect{rect->x + 1, rect->y, rect->w - 2, rect->h - 1}, radius, plate, plate);
        return true;
    }
    case ui::Surface::SELECTION_BAR:
        ui::FillDown(*rect, SELECTION_FILL, SELECTION_FILL);
        ui::FillDown(Rect{rect->x, rect->y, SELECTION_MARK_WIDTH, rect->h}, GREEN, GREEN);
        return true;
    case ui::Surface::BUTTON:
    case ui::Surface::KEY:
    case ui::Surface::CHOICE:
    case ui::Surface::SELECTOR:
        if (lit) {
            ui::FillRounded(*rect, radius, GREEN, GREEN);
        } else {
            ui::FillRounded(*rect, radius, CONTROL_FILL, CONTROL_FILL);
            ui::StrokeRounded(*rect, radius, 1, PANEL_EDGE);
        }
        if (focused)
            ui::StrokeRounded(*rect, radius, 2, PALE_GREEN);
        return true;
    }
    return false;
}

ui::Theme DashTheme()
{
    ui::Theme theme = ui::PlainTheme();
    theme.accent = GREEN;
    theme.accentLight = LIGHT_GREEN;
    theme.accentPale = PALE_GREEN;
    theme.accentDark = DARK_GREEN;
    theme.accentDeep = BACKGROUND;
    theme.textOnAccent = BACKGROUND;
    theme.text = TEXT;
    theme.dimText = DIM_TEXT;
    theme.warning = AMBER;
    theme.error = RED;
    theme.metal = ui::MakeColour(0x6A727A);
    theme.panelTop = PANEL_FILL;
    theme.panelBottom = PANEL_FILL;
    theme.plateTop = CONTROL_FILL;
    theme.plateBottom = CONTROL_FILL;
    theme.track = CONTROL_FILL;
    theme.headingPlate = PANEL_FILL;
    theme.panelRadius = 8;
    theme.buttonRadius = 6;
    theme.glow = 0;
    theme.tabText = ui::MakeColour(0xC4CAC6);
    theme.selectedTabText = TEXT;
    theme.background = ui::Background::GRADIENT;
    theme.backgroundTop = BACKGROUND;
    theme.backgroundBottom = BACKGROUND;
    theme.scanlines = false;
    theme.darkSides = false;
    theme.flatShading = true;
    theme.litLampRing = ui::MakeColour(0xC2CCC4);
    theme.onLampFill = GREEN;
    theme.buttonAFill = GREEN;
    theme.drawSurface = DrawFlatSurface;
    theme.stillSelection = true;
    theme.hideSelectionChevron = true;
    theme.hideMenuChevron = true;
    theme.statusLineGap = CARD_LINE_GAP;
    theme.statusBlockGap = CARD_BLOCK_GAP;
    return theme;
}

// The theme with Vegur in it: the text at TEXT_FONT_HEIGHT, and each part drawn larger in a font loaded at its size
// and drawn at scale 1 (a loaded font stretched is soft). The theme is left as it was when the font cannot be loaded.
void LoadFonts()
{
    std::optional<ui::Font> text = canvas::LoadFont(FONT_FILE, sizeof(FONT_FILE), TEXT_FONT_HEIGHT);
    if (!text) {
        Log(LogKind::WARNING, "font: Vegur could not be loaded; the built-in font is used");
        return;
    }
    static_cast<void>(canvas::SetLetterSpacing(*text, LETTER_SPACING));
    ui::Theme theme = ui::GetTheme();
    theme.font = *text;
    theme.buttonTextScale = 1;
    // The tree's rows as low as the text allows, its titles in the text's size and colour (a large label's).
    theme.treeRowHeight = ui::GetTextHeight(1, *text) + TREE_ROW_ROOM;
    theme.ownTreeLabelFont = true;
    theme.treeLabelFont = *text;
    state.mediumFont = canvas::LoadFont(FONT_FILE, sizeof(FONT_FILE), MEDIUM_FONT_HEIGHT);
    state.largeFont = canvas::LoadFont(FONT_FILE, sizeof(FONT_FILE), LARGE_FONT_HEIGHT);
    if (state.mediumFont) {
        static_cast<void>(canvas::SetLetterSpacing(*state.mediumFont, LETTER_SPACING));
        theme.ownButtonFont = true;
        theme.buttonFont = *state.mediumFont;
    }
    if (state.largeFont) {
        static_cast<void>(canvas::SetLetterSpacing(*state.largeFont, LETTER_SPACING));
        theme.ownMenuFont = true;
        theme.menuFont = *state.largeFont;
        theme.menuTextScale = 1;
        theme.ownDialogTitleFont = true;
        theme.dialogTitleFont = *state.largeFont;
        theme.dialogTitleScale = 1;
    }
    ui::SetTheme(theme);
}

// Text larger than the rest: in font at scale 1, or without it (the font was not loaded) the theme's font stretched.
struct LargerText {
    std::optional<ui::Font> font;
    float scale;  // the theme's font's scale without font

    float Measure(std::string_view text) const
    {
        return font ? ui::MeasureText(text, 1, *font) : ui::MeasureText(text, scale);
    }

    float GetHeight() const
    {
        return font ? ui::GetTextHeight(1, *font) : ui::GetTextHeight(scale);
    }

    void Draw(float x, float y, std::string_view text, Colour colour) const
    {
        if (font)
            ui::DrawTextInFont(x, y, text, colour, 1, *font);
        else
            ui::DrawText(x, y, text, colour, scale);
    }
};

LargerText MediumText()
{
    return LargerText{state.mediumFont, 1.5f};
}

LargerText LargeText()
{
    return LargerText{state.largeFont, 2};
}

// --- The logo

void DrawLogo(float t)
{
    if (state.logo == nullptr)
        return;
    Rect where{(state.width - LOGO_WIDTH) / 2, 2, LOGO_WIDTH, LOGO_HEIGHT};
    float fadeIn = ui::SmoothStep(t / 0.6f);
    canvas::DrawTexture(state.logo, where, Colour{1, 1, 1, fadeIn}, Blend::BLEND);
    Colour rule = ui::FadeColour(DARK_GREEN, fadeIn);
    ui::FillAcross(Rect{where.x + RULE_OUTER, where.y + RULE_Y, RULE_LEFT_END - RULE_OUTER, 1}, rule, rule);
    ui::FillAcross(Rect{where.x + RULE_RIGHT_START, where.y + RULE_Y, LOGO_WIDTH - RULE_OUTER - RULE_RIGHT_START, 1}, rule, rule);
}

// The room for the LIVE status, from the logo's letters to the screen's right margin.
float GetLoginStatusRoom()
{
    constexpr float LOGO_LETTERS_WIDTH = 270;  // the logo's top line, in the middle of its picture
    return (state.width - LOGO_LETTERS_WIDTH) / 2 - MARGIN - 14;
}

// At the screen's top right, right-justified beside the logo: LIVE and who is logged in, in green, or dim that no one is.
void DrawLoginStatus(const View &view)
{
    constexpr float TOP = 8;
    float right = state.width - MARGIN - 6;
    float room = GetLoginStatusRoom();
    bool active = !view.loginLine.empty();
    Colour colour = active ? LIGHT_GREEN : DIM_TEXT;
    static std::string shortened;
    std::string_view heading = ui::Translate(live_profiles::LOGIN_HEADING);
    ui::DrawText(right - ui::MeasureText(heading), TOP, heading, colour);
    std::string_view line = ui::ShortenToWidth(active ? std::string_view(view.loginLine) : ui::Translate(live_profiles::LOGIN_INACTIVE), room, 1, shortened);
    ui::DrawText(right - ui::MeasureText(line), TOP + ui::GetTextHeight(), line, colour);
}

// What arrived for the gamertag that is logged in, in orange across the middle of the logo's letters, over every tab
// and dialog. A text that would reach the LIVE status beside the logo is cut with an ellipsis.
void DrawLoginToast(const View &view)
{
    constexpr float LOGO_LETTERS_MIDDLE = 35;
    constexpr float HEIGHT_OF_PLATE = 26;
    constexpr float SIDE_PADDING = 14;
    constexpr float GAP = 10;
    const ui::ToastOptions orange{.fillTop = ui::MakeColour(0xFAD29A), .fillBottom = ui::MakeColour(0xF8C278), .edge = ui::MakeColour(0xD9801A),
                                  .edgeWidth = 2.5f, .text = ui::MakeColour(0x2A1A06), .height = HEIGHT_OF_PLATE, .sidePadding = SIDE_PADDING,
                                  .cornerRadius = 6, .hideGlow = true};
    if (view.loginToast.text.empty())
        return;
    float statusWidth = MARGIN + 6 + std::min(ui::MeasureText(view.loginLine), GetLoginStatusRoom());
    static ui::Toast shown;
    static std::string shortened;
    shown = view.loginToast;
    shown.text.assign(ui::ShortenToWidth(view.loginToast.text, state.width - 2 * (statusWidth + GAP + SIDE_PADDING), 1, shortened));
    ui::DrawToast(shown, state.width / 2, LOGO_LETTERS_MIDDLE - HEIGHT_OF_PLATE / 2, orange);
}

// --- What the panels say

// The screen's texts are written into buffers on the stack, or into strings kept between frames and assigned in
// place, so a steady frame and the periodic refresh of the card and the addresses allocate nothing.

// Writes text printf's way into buffer and gives what was written.
template <size_t SIZE>
__attribute__((format(printf, 2, 3))) std::string_view Format(char (&buffer)[SIZE], const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int written = std::vsnprintf(buffer, SIZE, format, arguments);
    va_end(arguments);
    return std::string_view(buffer, static_cast<size_t>(std::clamp(written, 0, static_cast<int>(SIZE) - 1)));
}

// A size in the largest unit that keeps it readable: "1.4 MB".
template <size_t SIZE>
std::string_view FormatBytes(char (&buffer)[SIZE], double bytes)
{
    if (bytes >= 1024.0 * 1024 * 1024)
        return Format(buffer, "%.1f GB", bytes / (1024.0 * 1024 * 1024));
    if (bytes >= 1024.0 * 1024)
        return Format(buffer, "%.1f MB", bytes / (1024.0 * 1024));
    return Format(buffer, "%.0f KB", bytes / 1024.0);
}

template <size_t SIZE>
std::string_view FormatDuration(char (&buffer)[SIZE], double seconds)
{
    long whole = static_cast<long>(seconds + 0.5);
    if (whole >= 3600)
        return Format(buffer, "%ld:%02ld:%02ld", whole / 3600, whole / 60 % 60, whole % 60);
    return Format(buffer, "%ld:%02ld", whole / 60, whole % 60);
}

// The length of a view as printf's "%.*s" takes it.
int LengthOf(std::string_view text)
{
    return static_cast<int>(text.size());
}

// A deploy time as the list shows it: the time of day for today's, else the date (the console's local time); empty
// when the time is not known.
template <size_t SIZE>
std::string_view FormatDeployTime(char (&buffer)[SIZE], time_t deployed)
{
    SDL_DateTime then{};
    SDL_DateTime now{};
    SDL_Time current = 0;
    if (deployed <= 0 || !SDL_GetCurrentTime(&current) || !SDL_TimeToDateTime(static_cast<SDL_Time>(deployed) * SDL_NS_PER_SECOND, &then, true)
        || !SDL_TimeToDateTime(current, &now, true))
        return {};
    constexpr const char *MONTHS[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    if (then.year == now.year && then.month == now.month && then.day == now.day)
        return Format(buffer, "%02d:%02d", then.hour, then.minute);
    return Format(buffer, "%s %d", MONTHS[std::clamp(then.month, 1, 12) - 1], then.day);
}

// A deploy folder's title as the tree's right end shows it: its size and when it was deployed.
template <size_t SIZE>
std::string_view FormatDeployInfo(char (&buffer)[SIZE], const titles::InstalledTitle &title)
{
    char bytes[32];
    char time[16];
    std::string_view size = FormatBytes(bytes, static_cast<double>(title.bytes));
    std::string_view deployed = FormatDeployTime(time, title.deployed);
    return Format(buffer, "%.*s  %.*s", LengthOf(size), size.data(), LengthOf(deployed), deployed.data());
}

// An address as text: "192.0.2.10" (xodk::network::FormatAddress gives the same as a std::string, which allocates).
template <size_t SIZE>
std::string_view FormatAddress(char (&buffer)[SIZE], const xodk::network::Ipv4Address &address)
{
    return Format(buffer, "%u.%u.%u.%u", address.octets[0], address.octets[1], address.octets[2], address.octets[3]);
}

// The console's addresses and link while the network runs, read at most once a second (zero while it does not run, the
// MAC address kept): reading them asks the network card's PHY for the link, and the network's own start (DHCP) talks
// to the PHY too, so the screen stays away from it then and asks rarely otherwise.
const xodk::network::InterfaceAddresses &NetworkAddresses()
{
    constexpr auto INTERVAL = std::chrono::seconds(1);
    ftp::NetworkState network = ftp::GetNetworkState();
    bool running = network == ftp::NetworkState::RUNNING || network == ftp::NetworkState::SERVER_FAILED;
    if (!running) {
        std::array<uint8_t, 6> mac = state.addresses.macAddress;
        state.addresses = {};
        state.addresses.macAddress = mac;
        state.addressesReadAt = {};
        return state.addresses;
    }
    Clock::time_point now = Clock::now();
    if (state.addressesReadAt == Clock::time_point{} || now - state.addressesReadAt >= INTERVAL) {
        state.addresses = xodk::network::GetAddresses();
        state.addressesReadAt = now;
    }
    return state.addresses;
}

// Whether the network runs and its card has no cable (unknown, so false, while it does not run).
bool IsCableOut()
{
    const xodk::network::InterfaceAddresses &addresses = NetworkAddresses();
    return addresses.address != xodk::network::Ipv4Address{} && !addresses.linkUp;
}

// What the screen knows of the debugger, for debugger_line.
debugger_line::Facts DebuggerFacts(const console_status::Debugger &debugger, bool loaded)
{
    return debugger_line::Facts{loaded, debugger.statusText, debugger.name, debugger.staticAddress, debugger.ownBits, IsCableOut()};
}

// The console's address while the network runs, else empty.
template <size_t SIZE>
std::string_view FormatCurrentAddress(char (&buffer)[SIZE])
{
    ftp::NetworkState network = ftp::GetNetworkState();
    if (network != ftp::NetworkState::RUNNING && network != ftp::NetworkState::SERVER_FAILED)
        return {};
    return FormatAddress(buffer, NetworkAddresses().address);
}

const char *ExitActionName(ExitAction action)
{
    switch (action) {
    case ExitAction::BOOT_MANAGER:
        return "OXOS BOOT MANAGER";
    case ExitAction::DASHBOARD:
        return "DASHBOARD";
    case ExitAction::REBOOT:
        return "REBOOT";
    case ExitAction::POWER_OFF:
        return "POWER OFF";
    }
    return "";
}

Colour ColourOf(LogKind kind)
{
    switch (kind) {
    case LogKind::COMMAND:
        return DIM_TEXT;
    case LogKind::SUCCESS:
        return LIGHT_GREEN;
    case LogKind::WARNING:
        return AMBER;
    case LogKind::FAILURE:
        return RED;
    case LogKind::INFO:
        break;
    }
    return TEXT;
}

// --- The console card, beside every tab

float CardWidth()
{
    return state.width > 700 ? 262 : 200;
}

// The tabs and their panel, right of the card.
Rect TabsArea()
{
    float x = MARGIN + CardWidth() + PANEL_GAP;
    return Rect{x, state.tabsY, state.width - MARGIN - x, state.panelBottom - state.tabsY};
}

// The panel under the tabs, which each tab fills (as DrawTabs lays it out).
Rect TabPanel()
{
    return ui::GetTabsPanelArea(TabsArea());
}

// The card's lines under its statuses, on the step of a status's lines (the theme's statusLineGap); a bar is centred
// on its line.
constexpr float CARD_BAR_HEIGHT = 7;

float CardLineStep()
{
    return ui::GetTextHeight() + CARD_LINE_GAP;
}

float CentreBar(float lineY)
{
    return lineY + (ui::GetTextHeight() - CARD_BAR_HEIGHT) / 2;
}

void DrawTransfer(float x, float *y, float width, const char *label, const TransferView &transfer)
{
    char bytes[32];
    char text[96];
    std::string_view rate = FormatBytes(bytes, transfer.bytesPerSecond);
    std::string_view speed = Format(text, "%.*s/S", LengthOf(rate), rate.data());
    ui::DrawText(x, *y, label, LIGHT_GREEN);
    ui::DrawText(x + width - ui::MeasureText(speed), *y, speed, TEXT);
    *y += CardLineStep();
    float fraction = transfer.total > 0 ? static_cast<float>(std::clamp(static_cast<double>(transfer.done) / static_cast<double>(transfer.total), 0.0, 1.0))
                                        : 0.0f;
    ui::DrawProgressBar(Rect{x, CentreBar(*y), width, CARD_BAR_HEIGHT}, fraction);
    *y += CardLineStep();
    char duration[32];
    std::string_view left = transfer.total > 0 && transfer.bytesPerSecond > 0
                                ? FormatDuration(duration, static_cast<double>(transfer.total - transfer.done) / transfer.bytesPerSecond)
                                : std::string_view();
    std::string_view name = transfer.running > 1 ? Format(text, "%s +%d", transfer.name.c_str(), transfer.running - 1) : std::string_view(transfer.name);
    static std::string shortened;
    ui::DrawText(x, *y, ui::ShortenToWidth(name, width - ui::MeasureText(left) - 8, 1, shortened), DIM_TEXT);
    ui::DrawText(x + width - ui::MeasureText(left), *y, left, DIM_TEXT);
    *y += CardLineStep() + CARD_BLOCK_GAP;
}

// The card's texts, made again a few times a second (RefreshClock) and drawn from these in between. The strings keep
// their room, so making them again allocates nothing.
struct Card {
    Lamp ftpLamp = Lamp::WAITING;
    std::vector<ui::StatusLine> ftpLines;
    const char *debuggerName = "DEBUGGER";
    Lamp debuggerLamp = Lamp::OFF;
    std::vector<ui::StatusLine> debuggerLines;
    std::string kernel;
    char mac[24] = "";
    std::vector<std::string> driveSpaces;
};

// Writes a status line into lines at index, growing the list to hold it and reusing the line's string.
void SetLine(std::vector<ui::StatusLine> &lines, size_t index, Colour colour, std::string_view text)
{
    if (lines.size() <= index)
        lines.resize(index + 1);
    lines[index].text.assign(text);
    lines[index].colour = colour;
}

// The console card's two statuses from the live state: the FTP server (green: working; amber: waiting; red: an error,
// with its reason, as the network retries) and the debugger (its address on the LAN and its serial port, and whether gdb
// is attached and over which; greyed out when disabled).
void MakeCard(const console_status::ConsoleStatus &console, Card &card)
{
    static ftp::NetworkStatus network;
    ftp::ReadNetworkStatus(network);
    bool up = network.state == ftp::NetworkState::RUNNING || network.state == ftp::NetworkState::SERVER_FAILED;
    bool cableOut = IsCableOut();
    size_t clients = CountClients();
    char text[96];
    char address[20];
    size_t count = 0;
    card.ftpLamp = Lamp::WAITING;
    if (up) {
        std::string_view current = FormatCurrentAddress(address);
        SetLine(card.ftpLines, count++, TEXT, Format(text, "IP: %.*s", LengthOf(current), current.data()));
    }
    if (up && cableOut) {
        card.ftpLamp = Lamp::FAILED;
        SetLine(card.ftpLines, count++, RED, "NO CABLE");
    } else if (network.state == ftp::NetworkState::SERVER_FAILED) {
        card.ftpLamp = Lamp::FAILED;
        SetLine(card.ftpLines, count++, RED, network.detail);
    } else if (up) {
        card.ftpLamp = Lamp::ON;
        if (clients == 0)
            SetLine(card.ftpLines, count++, DIM_TEXT, "PORT 21  NO CLIENTS");
        else
            SetLine(card.ftpLines, count++, LIGHT_GREEN, Format(text, "PORT 21  %u %s", static_cast<unsigned>(clients), clients == 1 ? "CLIENT" : "CLIENTS"));
    } else if (network.state == ftp::NetworkState::STOPPED) {
        card.ftpLamp = Lamp::OFF;
        SetLine(card.ftpLines, count++, DIM_TEXT, "STOPPED");
    } else if (cableOut) {
        card.ftpLamp = Lamp::FAILED;
        SetLine(card.ftpLines, count++, RED, "NO CABLE, RETRYING");
    } else if (!network.detail.empty()) {
        card.ftpLamp = Lamp::FAILED;
        SetLine(card.ftpLines, count++, RED, Format(text, "%s, RETRYING", network.detail.c_str()));
    } else {
        SetLine(card.ftpLines, count++, AMBER, network.manualAddress ? "APPLYING STATIC ADDRESS" : "WAITING FOR DHCP");
    }
    card.ftpLines.resize(count);

    // The debugger's lines: white address while it has one, green serial while gdb is attached over it.
    const console_status::Debugger &debugger = console.debugger;
    debugger_line::Transports transports = debugger_line::DescribeTransports(DebuggerFacts(debugger, true));
    // The serial port is connected while a PC talks on it (VS Code's serial bridge, gdb); with the serial transport on but
    // nothing talking, not connected.
    bool serialInUse = transports.serialHost;
    std::string_view shownAddress = transports.address;
    if (cableOut)
        shownAddress = "NO CABLE";
    else if (transports.address.empty())
        shownAddress = "NOT CONNECTED";
    card.debuggerName = "DEBUGGER";
    count = 0;
    SetLine(card.debuggerLines, count++, cableOut || transports.address.empty() ? DIM_TEXT : TEXT,
            Format(text, "IP: %.*s", LengthOf(shownAddress), shownAddress.data()));
    SetLine(card.debuggerLines, count++, serialInUse ? LIGHT_GREEN : DIM_TEXT,
            serialInUse ? "SERIAL: CONNECTED" : transports.serial ? "SERIAL: NOT CONNECTED" : "SERIAL: OFF");
    switch (debugger.state) {
    case console_status::DebuggerState::NONE:
        card.debuggerLamp = Lamp::OFF;
        count = 0;
        SetLine(card.debuggerLines, count++, DIM_TEXT, "NOT INSTALLED");
        break;
    case console_status::DebuggerState::DISABLED:
        card.debuggerName = "DEBUGGER (DISABLED)";
        card.debuggerLamp = Lamp::OFF;
        count = 0;
        break;
    case console_status::DebuggerState::FAILED:
        card.debuggerLamp = Lamp::FAILED;
        count = 0;
        SetLine(card.debuggerLines, count++, RED, "FAILED TO LOAD");
        break;
    case console_status::DebuggerState::INSTALLED:
        SetLine(card.debuggerLines, count++, LIGHT_GREEN, "INSTALLED");
        card.debuggerLamp = Lamp::ON;
        break;
    case console_status::DebuggerState::WAITING:
        SetLine(card.debuggerLines, count++, DIM_TEXT, "GDB NOT ATTACHED");
        card.debuggerLamp = Lamp::WAITING;
        break;
    case console_status::DebuggerState::CONNECTED:
        if (transports.attachedOver.empty())
            SetLine(card.debuggerLines, count++, LIGHT_GREEN, "GDB ATTACHED");
        else
            SetLine(card.debuggerLines, count++, LIGHT_GREEN,
                    Format(text, "GDB ATTACHED: %.*s", LengthOf(transports.attachedOver), transports.attachedOver.data()));
        card.debuggerLamp = Lamp::ON;
        break;
    }
    card.debuggerLines.resize(count);
}

// When text made from the console's live state (its address, the FTP server's clients, the debugger) is made again: a
// few times a second, and at once when the console's status changes, so a steady frame builds no strings.
struct RefreshClock {
    float next = -1;
    uint32_t revision = 0;

    bool Due()
    {
        float now = ui::GetTime();
        uint32_t current = console_status::GetRevision();
        if (next >= 0 && now < next && current == revision)
            return false;
        next = now + 0.25f;
        revision = current;
        return true;
    }
};

void DrawCard(const View &view, const console_status::ConsoleStatus &console, float slide)
{
    float width = CardWidth();
    // The card slides in from the left at the start.
    ui::OffsetScope slideIn(-(1 - slide) * (width + 40), 0);
    ui::Panel panel = ui::DrawPanel(Rect{MARGIN, state.tabsY, width, state.panelBottom - state.tabsY});
    ui::DrawPanelHeading(panel, "CONSOLE");

    static Card card;
    static RefreshClock clock;
    // The values' column: after the longer label, KERNEL.
    float valueX = panel.x + ui::MeasureText("KERNEL") + 8;
    if (clock.Due()) {
        MakeCard(console, card);
        static std::string shortened;
        card.kernel.assign(ui::ShortenToWidth(console.kernel, panel.x + panel.width - valueX, 1, shortened));
        const std::array<uint8_t, 6> &mac = NetworkAddresses().macAddress;
        static_cast<void>(Format(card.mac, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]));
        card.driveSpaces.resize(console.drives.size());
        for (size_t index = 0; index < console.drives.size(); index++) {
            char bytes[32];
            char text[48];
            std::string_view free = FormatBytes(bytes, static_cast<double>(console.drives[index].freeBytes));
            card.driveSpaces[index].assign(Format(text, "%.*s FREE", LengthOf(free), free.data()));
        }
    }
    float y = ui::DrawStatus(panel.x, panel.y, panel.width, "FTP SERVER", card.ftpLamp, card.ftpLines);
    y = ui::DrawStatus(panel.x, y, panel.width, card.debuggerName, card.debuggerLamp, card.debuggerLines);

    // Under a divider: the transfers while files move, else the kernel, the MAC address and the drives' free space.
    ui::DrawDivider(panel.x, y - 3, panel.width);
    y += 1 + CARD_BLOCK_GAP;
    float bottom = panel.rect.y + panel.rect.h - 6;
    if (view.upload.running > 0 || view.download.running > 0) {
        if (view.upload.running > 0)
            DrawTransfer(panel.x, &y, panel.width, "UPLOAD", view.upload);
        if (view.download.running > 0 && y + 3 * CardLineStep() <= bottom)
            DrawTransfer(panel.x, &y, panel.width, "DOWNLOAD", view.download);
        return;
    }
    ui::DrawText(panel.x, y, "KERNEL", DIM_TEXT);
    ui::DrawText(valueX, y, card.kernel, TEXT);
    y += CardLineStep();
    ui::DrawText(panel.x, y, "MAC", DIM_TEXT);
    ui::DrawText(valueX, y, card.mac, TEXT);
    y += CardLineStep();
    // Every drive's bar is as wide as the others: the room left of the widest free space there can be.
    float barX = panel.x + ui::MeasureText("W") + 6;
    float barWidth = panel.x + panel.width - ui::MeasureText("1023.9 MB FREE") - 8 - barX;
    for (size_t index = 0; index < console.drives.size() && index < card.driveSpaces.size(); index++) {
        const console_status::DriveSpace &drive = console.drives[index];
        if (y + ui::GetTextHeight() > bottom)
            break;
        const std::string &space = card.driveSpaces[index];
        ui::DrawText(panel.x, y, std::string_view(&drive.letter, 1), TEXT);
        double used = drive.totalBytes > 0 ? 1.0 - static_cast<double>(drive.freeBytes) / static_cast<double>(drive.totalBytes) : 0;
        ui::DrawProgressBar(Rect{barX, CentreBar(y), barWidth, CARD_BAR_HEIGHT}, static_cast<float>(used), used > 0.9);
        ui::DrawText(panel.x + panel.width - ui::MeasureText(space), y, space, DIM_TEXT);
        y += CardLineStep();
    }
}

// --- The TITLES tab: the title folders as a tree

// Whether node's row shows a development build's size and deploy time: a title's folder in the deploy folder, and an
// XBE there without a folder of its own, once it is read.
bool ShowsDeployInfo(const View &view, const TitleNode &node)
{
    if (!node.deploy || node.title < 0)
        return false;
    if (node.kind == TitleNodeKind::FOLDER)
        return true;
    return node.kind == TitleNodeKind::XBE && !view.titleList.titles[static_cast<size_t>(node.title)].ownsFolder;
}

// What a title folder's row says at its right: that it is still read, how many titles it holds, or that it holds none.
constexpr const char *LOADING_TEXT = "LOADING...";

void FormatTitleCount(const TitleNode &node, std::string &info)
{
    if (node.unavailable) {
        info.clear();
    } else if (node.loading) {
        info.assign(LOADING_TEXT);
    } else if (node.count > 0) {
        char text[32];
        std::snprintf(text, sizeof(text), "%d %s", node.count, node.count == 1 ? "TITLE" : "TITLES");
        info.assign(text);
    } else {
        info.assign(node.hasFolders ? "" : "NO TITLES");
    }
}

// A node of the title folders' tree as the tree widget draws it: title folders and plain folders by their names (a
// folder not read yet is a plain one until it is), titles' folders as titles (the tree's large labels, which the theme
// draws in the text's colour at the text's size), XBEs by their file names with their certificate's name after them;
// at the right a title folder's count, a development build's size and deploy time. A title folder that cannot be
// listed is dim, says so and does not open. The row's picture is put in afterwards (BindTitlePictures).
ui::TreeNode MakeTreeNode(const View &view, const TitleNode &node)
{
    ui::TreeNode tree;
    tree.depth = node.depth;
    tree.open = node.open;
    switch (node.kind) {
    case TitleNodeKind::TITLE_FOLDER:
        tree.label = node.label;
        tree.icon = ui::TreeIcon::FOLDER;
        if (node.unavailable) {
            tree.dimmed = true;
            tree.note = node.deploy ? "(DEPLOY TARGET, UNAVAILABLE)" : "(UNAVAILABLE)";
            break;
        }
        tree.expandable = true;
        tree.highlighted = node.deploy;
        tree.note = node.deploy ? "(DEPLOY TARGET)" : "";
        FormatTitleCount(node, tree.info);
        break;
    case TitleNodeKind::SUBFOLDER:
        tree.label = node.label;
        tree.icon = ui::TreeIcon::FOLDER;
        tree.expandable = true;
        break;
    case TitleNodeKind::FOLDER: {
        tree.label = node.label;
        tree.labelScale = 1.5f;
        tree.icon = ui::TreeIcon::FOLDER;
        tree.expandable = true;
        break;
    }
    case TitleNodeKind::XBE: {
        tree.label = ui::UpperCase(node.label);
        tree.icon = ui::TreeIcon::FILE;
        if (node.title >= 0) {
            const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(node.title)];
            tree.detail = title.certificateName.empty() ? "" : "(" + title.certificateName + ")";
        }
        break;
    }
    case TitleNodeKind::LOADING:
        tree.label = node.label;
        tree.dimmed = true;
        break;
    }
    if (ShowsDeployInfo(view, node)) {
        char info[64];
        tree.info = FormatDeployInfo(info, view.titleList.titles[static_cast<size_t>(node.title)]);
        tree.infoInAccent = true;
    }
    return tree;
}

// The TITLES tab's nodes and the rows the tree draws for them. They are made again whole only when rows are added or
// removed (a folder opens or closes, a folder's names arrive, the settings change); when an entry's details arrive,
// its own row alone is made again, so a folder of hundreds of titles fills in without the list being built once more.
// Once a minute the deploy times are written again into the rows' own strings (a deploy time shows the time of day, or
// the date once the day has passed, and the clock may be set after the start). A steady frame builds no strings.
struct TitleTree {
    bool made = false;
    uint32_t treeRevision = 0;
    uint32_t structureRevision = 0;
    uint32_t detailRevision = 0;
    uint32_t settingsRevision = 0;
    int64_t minute = 0;
    std::vector<TitleNode> nodes;
    std::vector<ui::TreeNode> rows;
    std::string selectedKey;       // the selected node's key when selected was found
    size_t selected = 0;           // its index in nodes, 0 when it is not there
    int direction = 0;             // the way the selection moved last: -1 up, 1 down
    bool focusStale = true;        // the rows around the selection changed: the focus and the pictures follow
    titles::Focus focus;           // what the list should read first
    std::vector<int> wantedPictures;   // the titles whose pictures the rows around the selection show
    std::vector<int> releasedSlots;    // scratch: the picture slots PlanPictureSlots freed
    size_t boundFirst = 0;         // the rows that may hold a picture's texture: [boundFirst, boundEnd)
    size_t boundEnd = 0;
};

TitleTree titleTree;

// Gives each row around the selected one the texture of its picture, where the screen holds it, and takes the
// textures out of the rows that were given one before: only rows in that band draw pictures.
void BindTitlePictures(TitleTree &tree)
{
    for (size_t index = tree.boundFirst; index < tree.boundEnd && index < tree.rows.size(); index++)
        tree.rows[index].picture = nullptr;
    size_t reach = static_cast<size_t>(PICTURE_ROWS);
    tree.boundFirst = tree.selected > reach ? tree.selected - reach : 0;
    tree.boundEnd = std::min(tree.rows.size(), tree.selected + reach + 1);
    for (size_t index = tree.boundFirst; index < tree.boundEnd; index++) {
        int slot = titles::FindPictureSlot(state.pictureSlots, tree.nodes[index].picture);
        tree.rows[index].picture = slot >= 0 ? state.pictureTextures[static_cast<size_t>(slot)] : nullptr;
    }
}

// What follows the rows around the selection: which entries the list reads first, which pictures the screen keeps
// (the others' textures are destroyed) and which it still waits for.
void UpdateTitleFocus(TitleTree &tree)
{
    FindFocus(tree.nodes, tree.selected, tree.direction, &tree.focus, &tree.wantedPictures);
    tree.focus.urgent = tree.selected < tree.nodes.size() ? tree.nodes[tree.selected].entry : titles::EntryRef{};
    // The slots of the rows that left are free for the pictures that come (their textures stay, to be written into).
    titles::PlanPictureSlots(&state.pictureSlots, tree.wantedPictures, &tree.releasedSlots, &tree.focus.pictures);
    // Without a screen no texture is made: no picture is asked for.
    if (!state.open)
        tree.focus.pictures.clear();
    BindTitlePictures(tree);
    tree.focusStale = false;
}

const TitleTree &CurrentTitleTree(const View &view)
{
    TitleTree &tree = titleTree;
    const titles::TitleList &list = view.titleList;
    SDL_Time now = 0;
    int64_t minute = SDL_GetCurrentTime(&now) ? static_cast<int64_t>(now / (SDL_NS_PER_SECOND * 60)) : 0;
    uint32_t settingsRevision = settings::GetRevision();
    bool whole = !tree.made || tree.treeRevision != view.treeRevision || tree.structureRevision != list.structureRevision
                 || tree.settingsRevision != settingsRevision;
    if (whole) {
        tree.made = true;
        tree.treeRevision = view.treeRevision;
        tree.structureRevision = list.structureRevision;
        tree.detailRevision = list.detailRevision;
        tree.settingsRevision = settingsRevision;
        tree.minute = minute;
        tree.nodes = ListTitleNodes(list, view.openFolders);
        tree.rows.clear();
        for (const TitleNode &node : tree.nodes)
            tree.rows.push_back(MakeTreeNode(view, node));
        tree.selectedKey.clear();
        tree.boundFirst = 0;
        tree.boundEnd = 0;
        tree.focusStale = true;
    } else if (tree.detailRevision != list.detailRevision) {
        // Details arrived: the rows of the entries that changed, and the title folders' counts.
        tree.detailRevision = list.detailRevision;
        for (size_t index = 0; index < tree.nodes.size(); index++) {
            TitleNode &node = tree.nodes[index];
            if (node.entry.folder < 0)
                continue;
            const titles::ListedFolder &folder = list.listedFolders[static_cast<size_t>(node.entry.folder)];
            if (node.kind == TitleNodeKind::TITLE_FOLDER) {
                RefreshTitleNode(list, view.openFolders, &node);
                static std::string info;
                FormatTitleCount(node, info);
                if (tree.rows[index].info != info)
                    tree.rows[index].info.assign(info);
            } else if (node.entry.entry >= 0 && folder.entries[static_cast<size_t>(node.entry.entry)].version != node.version) {
                RefreshTitleNode(list, view.openFolders, &node);
                tree.rows[index] = MakeTreeNode(view, node);
            }
        }
        tree.focusStale = true;
    } else if (tree.minute != minute) {
        tree.minute = minute;
        for (size_t index = 0; index < tree.nodes.size(); index++) {
            const TitleNode &node = tree.nodes[index];
            if (!ShowsDeployInfo(view, node))
                continue;
            char info[64];
            tree.rows[index].info.assign(FormatDeployInfo(info, list.titles[static_cast<size_t>(node.title)]));
        }
    }
    if (tree.selectedKey != view.selectedNode || whole) {
        size_t before = tree.selected;
        tree.selected = 0;
        for (size_t index = 0; index < tree.nodes.size(); index++) {
            if (tree.nodes[index].key == view.selectedNode)
                tree.selected = index;
        }
        if (!whole && tree.selected != before)
            tree.direction = tree.selected > before ? 1 : -1;
        tree.selectedKey = view.selectedNode;
        tree.focusStale = true;
    }
    if (tree.focusStale)
        UpdateTitleFocus(tree);
    return tree;
}

// The TITLES tab: the title folders as a tree, as VS Code's XODK view shows them, sliding in when the tab opens.
void DrawBuilds(const View &view, const Rect &panel, float slide)
{
    const TitleTree &tree = CurrentTitleTree(view);
    if (tree.nodes.empty())
        return;
    ui::OffsetScope slideIn((1 - slide) * 30, 0);
    ui::DrawTree(Rect{panel.x + 8, panel.y + 8, panel.w - 14, panel.h - 16}, tree.rows, static_cast<int>(tree.selected), state.titles);
}

// The question before a build is deleted, or why it cannot be. The dialog is kept and made again only when what it
// says changes, so a question that stays up allocates nothing.
void DrawDeleteConfirmation(const View &view)
{
    if (view.deleteTitle < 0 || view.deleteTitle >= static_cast<int>(view.titleList.titles.size()))
        return;
    static ui::Dialog dialog;
    static int madeFor = -1;
    static uint32_t madeAtRevision = 0;
    static std::string madeRefusal;
    if (madeFor != view.deleteTitle || madeAtRevision != view.treeRevision || madeRefusal != view.deleteRefusal) {
        const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(view.deleteTitle)];
        char bytes[32];
        dialog.kind = ui::DialogKind::WARNING;
        dialog.title = "DELETE " + ui::UpperCase(title.folder) + "?";
        dialog.detail = std::string(FormatBytes(bytes, static_cast<double>(title.bytes))) + "  " + ui::UpperCase(titles::GetOwnFolder(title));
        dialog.alert = view.deleteRefusal.empty() ? "THIS CANNOT BE UNDONE." : view.deleteRefusal;
        dialog.canConfirm = view.deleteRefusal.empty();
        madeFor = view.deleteTitle;
        madeAtRevision = view.treeRevision;
        madeRefusal = view.deleteRefusal;
    }
    ui::DrawDialog(TabPanel(), dialog);
}

// A question over the tab (EXIT's actions ask first): A YES and B NO; or a warning (deleting a profile), the same with
// a line in the warning's colour; or a notice (why settings were not saved, a service's details) with A OK; or a wait
// (reading the disc) with PLEASE WAIT. Kept and made again only when it changes, as the delete question. It stands in
// the middle of the tab's panel, which it dims; over the profile dialog, which covers the screen, in the middle of
// the screen, which it dims whole (live_friends::GetQuestionArea).
void DrawQuestion(const View &view)
{
    static ui::Dialog dialog;
    static std::string madeQuestion;
    static std::string madeDetail;
    static std::string madeAlert;
    static std::string madeAlternative;
    static bool madeKeepsCase = false;
    ui::DialogKind kind = view.questionIsWait      ? ui::DialogKind::WAIT
                          : view.questionIsNotice  ? ui::DialogKind::NOTICE
                          : view.questionIsWarning ? ui::DialogKind::WARNING
                                                   : ui::DialogKind::QUESTION;
    if (dialog.kind != kind || madeQuestion != view.question || madeDetail != view.questionDetail || madeAlert != view.questionAlert
        || madeAlternative != view.questionAlternative || madeKeepsCase != view.questionKeepsCase || dialog.cancellable != view.questionCancellable) {
        dialog.kind = kind;
        dialog.title = view.questionKeepsCase ? view.question : ui::UpperCase(view.question);
        dialog.detail = view.questionKeepsCase ? view.questionDetail : ui::UpperCase(view.questionDetail);
        dialog.alert = ui::UpperCase(view.questionAlert);
        dialog.body = "PLEASE WAIT";
        // A third answer on X; B then leaves the question.
        dialog.alternative = view.questionAlternative;
        dialog.cancel = view.questionAlternative.empty() ? "NO" : "CANCEL";
        // A wait that B cancels is of unknown length: a sweep, and the hint for B.
        dialog.cancellable = view.questionCancellable;
        dialog.sweep = view.questionCancellable;
        madeAlternative = view.questionAlternative;
        madeKeepsCase = view.questionKeepsCase;
        madeQuestion = view.question;
        madeDetail = view.questionDetail;
        madeAlert = view.questionAlert;
    }
    Rect tabPanel = TabPanel();
    live_friends::Box area = live_friends::GetQuestionArea(view.profileDialog.open, live_friends::Box{0, 0, state.width, HEIGHT},
                                                           live_friends::Box{tabPanel.x, tabPanel.y, tabPanel.w, tabPanel.h});
    ui::DrawDialog(Rect{area.x, area.y, area.width, area.height}, dialog);
}

// --- The subtitle, the tabs and the legend

// Whether A enables the XBOX LIVE services panel's highlighted row (makes it the active service), and whether the highlighted
// action of its profiles panel can be pressed (the XBOX LIVE tab's section has both).
bool CanEnableLiveRow(const View &view);
// The highlighted service's button, REGISTER or UNREGISTER; null when it cannot be pressed or there is none.
const char *GetRegistrationLabel(const View &view);
bool IsProfileActionUsable(const View &view);

// The address panel's height: two lines in the large font.
float GetAddressPanelHeight()
{
    return 2 * LargeText().GetHeight() + 2 * ADDRESS_PANEL_PADDING;
}

// Under the logo, a panel across the screen with two lines in the large font: the console's own address, which FTP and
// titles use ("FTP: A.B.C.D"), and the debugger's, which has a network card address of its own ("DEBUGGER:
// oxos-gdb.local / A.B.C.D", or why there is none). Until the console has an address, what its network is doing
// instead, flashing amber.
void DrawSubtitle(const console_status::ConsoleStatus &console, float t)
{
    float appear = ui::SmoothStep((t - 0.2f) / 0.5f);
    Rect panel{MARGIN, ADDRESS_PANEL_Y, state.width - 2 * MARGIN, GetAddressPanelHeight()};
    static_cast<void>(ui::DrawPanel(panel));
    // The lines are made again a few times a second (and when the console's status changes), not every frame.
    struct Subtitle {
        bool noAddress = false;
        bool failed = false;
        bool manualAddress = false;
        bool loaded = false;
        std::string lines[2];
    };
    static Subtitle shown;
    static RefreshClock clock;
    if (clock.Due()) {
        char text[96];
        char addressText[20];
        std::string_view address = FormatCurrentAddress(addressText);
        static ftp::NetworkStatus network;
        ftp::ReadNetworkStatus(network);
        const console_status::Debugger &debugger = console.debugger;
        shown.noAddress = address.empty();
        shown.failed = address.empty() && (!network.detail.empty() || IsCableOut());
        shown.manualAddress = network.manualAddress;
        shown.loaded = debugger.state == console_status::DebuggerState::WAITING || debugger.state == console_status::DebuggerState::CONNECTED
                       || debugger.state == console_status::DebuggerState::INSTALLED;
        std::string_view what = !shown.failed ? address : IsCableOut() ? std::string_view("NO CABLE") : std::string_view(network.detail);
        shown.lines[0].assign(Format(text, "FTP: %.*s", LengthOf(what), what.data()));
        debugger_line::Describe(DebuggerFacts(debugger, shown.loaded), shown.lines[1]);
    }
    LargerText large = LargeText();
    float room = panel.w - 24;
    float centre = panel.x + panel.w / 2;
    // No address: why, steady, when a start failed (it goes on retrying), else what it waits for, flashing.
    if (shown.noAddress && !shown.failed) {
        float blink = 0.55f + 0.45f * std::sin(t * 5);
        const char *text = shown.manualAddress ? "APPLYING STATIC ADDRESS..." : "WAITING FOR DHCP...";
        large.Draw(centre - large.Measure(text) / 2, ui::CentreIn(panel, large.GetHeight()), text, ui::FadeColour(AMBER, appear * blink));
        return;
    }
    float y = panel.y + ADDRESS_PANEL_PADDING;
    for (const std::string &line : shown.lines) {
        bool first = &line == &shown.lines[0];
        Colour colour = first ? (shown.failed ? AMBER : TEXT) : shown.loaded ? LIGHT_GREEN : DIM_TEXT;
        // A line too long for the panel is shortened (a long debugger name at 640 units).
        static std::string storage;
        std::string_view fitted = large.font ? ui::ShortenToWidth(line, room, 1, *large.font, storage) : ui::ShortenToWidth(line, room, large.scale, storage);
        large.Draw(centre - large.Measure(fitted) / 2, y, fitted, ui::FadeColour(colour, appear));
        y += large.GetHeight();
    }
}

// A tab's name; at 480p the shorter ones, so six fit.
std::string TabName(Tab tab)
{
    bool wide = state.width > 700;
    switch (tab) {
    case Tab::TITLES:
        return "TITLES";
    case Tab::LIVE:
        return wide ? "XBOX LIVE" : "LIVE";
    case Tab::ADDRESS:
        return "IP ADDRESS";
    case Tab::EXTENSIONS:
        return "EXTENSIONS";
    case Tab::LOG:
        return wide ? "ACTIVITY LOG" : "LOG";
    case Tab::EXIT:
        return "EXIT";
    }
    return "";
}

// The tabs joined to the panel each one fills, LT and RT at their ends; returns the panel.
ui::Panel DrawTabs(const View &view)
{
    // The names, kept between frames and made again when the width (480p's shorter names) changes.
    static std::vector<std::string> labels;
    static float labelsWidth = -1;
    if (labelsWidth != state.width) {
        labelsWidth = state.width;
        labels.clear();
        for (int index = 0; index < TAB_COUNT; index++)
            labels.push_back(TabName(static_cast<Tab>(index)));
    }
    return ui::DrawTabs(TabsArea(), labels, static_cast<int>(view.tab), state.tabs);
}

// The legend's hints, kept between frames: a hint is written into the entry already there, whose strings keep their
// room, so the legend allocates nothing once each of its states has shown.
struct Legend {
    std::vector<ui::Hint> hints;
    size_t count = 0;

    void Add(ui::ButtonGlyph glyph, std::string_view label)
    {
        if (hints.size() <= count)
            hints.emplace_back();
        hints[count].glyph = std::move(glyph);
        hints[count].label.assign(label);
        count++;
    }

    void Add(Button button, std::string_view label)
    {
        Add(ui::GamepadGlyph(button), label);
    }
};

// The legend: the triggers switch tabs, A selects, BACK reboots; while a text is typed, how to type it. The triggers
// move the caret of a keyboard without an input pattern alone: a pattern (an address, a key) is typed at its end, so
// its keyboard names no caret. The dash's version at the right, under the tabs' panel, where the hints leave room for it.
void DrawLegend(const View &view)
{
    static Legend legend;
    static const ui::ButtonGlyph triggers = ui::PillGlyph("LT RT");
    legend.count = 0;
    if (view.tab == Tab::ADDRESS && view.address.editing) {
        ui::GetKeyboardHints(view.address.keyboard, legend.hints);
        legend.count = legend.hints.size();
        if (view.address.keyboard.pattern == nullptr)
            legend.Add(triggers, "CARET");
    } else if (view.entry.open) {
        ui::GetKeyboardHints(view.entry.keyboard, legend.hints);
        legend.count = legend.hints.size();
        if (view.entry.keyboard.pattern == nullptr)
            legend.Add(triggers, "CARET");
    } else if (view.page.open && view.question.empty()) {
        legend.Add(Button::A, "SELECT");
        legend.Add(Button::B, "BACK");
    } else if (!view.question.empty() && view.questionIsWait) {
        // A wait has no buttons, but B where it can be cancelled.
        if (view.questionCancellable)
            legend.Add(Button::B, "CANCEL");
    } else if (!view.question.empty() && !view.questionAlternative.empty()) {
        legend.Add(Button::A, "YES");
        legend.Add(Button::X, view.questionAlternative);
        legend.Add(Button::B, "CANCEL");
    } else if (!view.question.empty() && view.questionIsNotice) {
        legend.Add(Button::A, "OK");
    } else if (!view.question.empty()) {
        legend.Add(Button::A, "YES");
        legend.Add(Button::B, "NO");
    } else if (view.tab == Tab::TITLES && view.confirmingDelete) {
        if (view.deleteRefusal.empty())
            legend.Add(Button::A, "YES");
        legend.Add(Button::B, "NO");
    } else if (view.profileDialog.open && view.profileDialog.phase == live_friends::Phase::ENTERING_PASSCODE) {
        // Every other button is an input of the pass code.
        legend.Add(Button::B, "CANCEL");
    } else if (view.profileDialog.open && view.profileDialog.messages.page == MessagePage::CHAT) {
        const MessagesView &messages = view.profileDialog.messages;
        if (messages.chatFocus.row >= messages.chat.size()) {
            legend.Add(Button::A, "WRITE");
        } else {
            const live_messages::Line &line = messages.chat[messages.chatFocus.row];
            if (live_messages::LineAction action = live_messages::GetLineAction(line); action != live_messages::LineAction::NONE)
                legend.Add(Button::A, live_messages::GetLineActionLabel(action));
            if (const char *remove = live_messages::GetRemoveLabel(line))
                legend.Add(Button::X, remove);
        }
        legend.Add(Button::B, "BACK");
    } else if (view.profileDialog.open && view.profileDialog.messages.page == MessagePage::COMPOSE) {
        const live_messages::Compose &compose = view.profileDialog.messages.compose;
        if (compose.area == live_messages::ComposeArea::RECIPIENT)
            legend.Add(Button::A, "TICK");
        else if (compose.area == live_messages::ComposeArea::TEXT)
            legend.Add(Button::A, "WRITE");
        else if (live_messages::GetComposeProblem(compose).empty())
            legend.Add(Button::A, live_messages::SEND_LABEL);
        legend.Add(Button::B, "BACK");
    } else if (view.profileDialog.open) {
        // The right pane's tabs show with the friends.
        if (view.profileDialog.phase == live_friends::Phase::READY)
            legend.Add(triggers, "TABS");
        // DELETE is pressed only while it is enabled; a row's action and the pane's button always.
        if (view.profileDialog.focus.area != live_friends::Area::PROFILE || view.profileDialog.deleteState.enabled)
            legend.Add(Button::A, "SELECT");
        if (view.profileDialog.tab == live_messages::PaneTab::INBOX && view.profileDialog.focus.area == live_friends::Area::ROW)
            legend.Add(Button::X, "DELETE");
        legend.Add(Button::B, "CLOSE");
    } else {
        legend.Add(triggers, "TABS");
        if (view.tab == Tab::TITLES) {
            const TitleTree &tree = CurrentTitleTree(view);
            const std::vector<TitleNode> &nodes = tree.nodes;
            if (!nodes.empty()) {
                const TitleNode &node = nodes[tree.selected];
                // A title folder that cannot be listed and a loading row have no action; DELETE shows only where B deletes.
                if (!node.unavailable && node.kind != TitleNodeKind::LOADING)
                    legend.Add(Button::A, node.kind == TitleNodeKind::XBE ? "LAUNCH" : node.open ? "CLOSE" : "OPEN");
                if (node.deletable)
                    legend.Add(Button::B, "DELETE");
            }
        } else if (view.tab == Tab::LIVE && !GetLiveTabAvailability(view).enabled) {
            // Without a network, and while the console's account is worked on, the tab takes no press.
        } else if (view.tab == Tab::LIVE && view.livePane == live_profiles::Pane::PROFILES) {
            // A opens the highlighted profile's dialog; an action is pressed only while it is enabled.
            static const ui::ButtonGlyph left = ui::PillGlyph("LEFT");
            if (!view.liveProfile.onActions)
                legend.Add(Button::A, "OPEN");
            else if (IsProfileActionUsable(view))
                legend.Add(Button::A, "SELECT");
            legend.Add(left, "SERVICES");
        } else if (view.tab == Tab::LIVE) {
            // A enables the highlighted service: nothing on the active one, or on one that cannot be; on the row's
            // button it presses that.
            static const ui::ButtonGlyph right = ui::PillGlyph("RIGHT");
            const char *registration = GetRegistrationLabel(view);
            if (view.liveOnButton && registration != nullptr)
                legend.Add(Button::A, registration);
            else if (CanEnableLiveRow(view))
                legend.Add(Button::A, "ENABLE");
            legend.Add(Button::Y, "DETAILS");
            legend.Add(right, !view.liveOnButton && registration != nullptr ? registration : "PROFILES");
        } else {
            legend.Add(Button::A, "SELECT");
        }
        if (view.titleDisc)
            legend.Add(Button::START, "LAUNCH DISC");
        legend.Add(Button::BACK, "REBOOT");
    }
    float hintsEnd = ui::DrawHints(MARGIN + 6, state.hintsY, std::span<const ui::Hint>(legend.hints.data(), legend.count));
    static const std::string version = std::string("XODK DASH ") + VERSION;
    Rect area = TabsArea();
    float versionX = area.x + area.w - ui::MeasureText(version);
    if (versionX > hintsEnd)
        ui::DrawText(versionX, ui::CentreIn(Rect{0, state.hintsY, 0, ui::GetHintsHeight()}, ui::GetTextHeight()), version, ui::FadeColour(GREEN, 0.6f));
}

// --- The IP ADDRESS tab

constexpr const char *ADDRESS_LABELS[] = {"ADDRESS", "MASK", "GATEWAY", "DNS 1", "DNS 2"};

// An address with three digits in every octet, as the editor shows it: "192.000.002.010".
template <size_t SIZE>
std::string_view FormatPaddedAddress(char (&buffer)[SIZE], const xodk::network::Ipv4Address &address)
{
    return Format(buffer, "%03u.%03u.%03u.%03u", address.octets[0], address.octets[1], address.octets[2], address.octets[3]);
}

// The height of the tab's rows, and where a row's value starts: after the longest label.
constexpr float ADDRESS_ROW_HEIGHT = 20;

float GetAddressValueX(float x)
{
    return x + 12 + ui::MeasureText("GATEWAY") + 12;
}

// An address in the editor's padded form, in the medium font, in the middle of row's height. Returns where it ends.
float DrawAddressValue(const xodk::network::Ipv4Address &address, const Rect &row, bool manual, bool selected)
{
    LargerText medium = MediumText();
    char text[20];
    std::string_view padded = FormatPaddedAddress(text, address);
    float x = GetAddressValueX(row.x);
    medium.Draw(x, ui::CentreIn(row, medium.GetHeight()), padded, manual ? (selected ? PALE_GREEN : TEXT) : DIM_TEXT);
    return x + medium.Measure(padded);
}

// After DNS 1's value, the Live service whose first DNS server it is, in brackets: "(Insignia)"; nothing for an address
// that is no service's or while the DNS servers are the network's own. The text is made again only when the address,
// whether it is set by hand or the services (xodk_dash.ini) change.
void DrawDnsServiceName(const address_settings::Editable &values, const Rect &row, float valueEnd)
{
    struct Shown {
        bool made = false;
        uint32_t settingsRevision = 0;
        bool manualDns = false;
        xodk::network::Ipv4Address address{};
        std::string name;  // in its brackets, or empty
    };
    static Shown shown;
    const xodk::network::Ipv4Address &address = values.addresses[static_cast<size_t>(address_settings::Address::PRIMARY_DNS)];
    uint32_t settingsRevision = settings::GetRevision();
    if (!shown.made || shown.settingsRevision != settingsRevision || shown.manualDns != values.manualDns || shown.address != address) {
        shown.made = true;
        shown.settingsRevision = settingsRevision;
        shown.manualDns = values.manualDns;
        shown.address = address;
        std::string name = FindDnsServiceName(values);
        shown.name = name.empty() ? "" : "(" + name + ")";
    }
    if (shown.name.empty())
        return;
    constexpr float GAP = 10;
    float room = row.x + row.w - valueEnd - GAP - 4;
    if (room <= 0)
        return;
    static std::string shortened;
    ui::DrawText(valueEnd + GAP, ui::CentreIn(row, ui::GetTextHeight()), ui::ShortenToWidth(shown.name, room, 1, shortened), DIM_TEXT);
}

// The address being typed: its text box in place of the value.
void DrawAddressBox(const AddressEditor &editor, const Rect &row)
{
    ui::DrawTextBox(Rect{GetAddressValueX(row.x), row.y + 1, ui::MeasureText("000.000.000.000") + 24, row.h - 2}, editor.box, true);
}

// APPLY and RESET side by side while changes are pending, else the button alone names (none when it is empty);
// highlighted is the lit column, -1 for none.
void DrawButtonRow(float x, float y, float width, const char *alone, bool pending, int highlighted)
{
    constexpr float HEIGHT_OF_BUTTON = ROW_H + 4;
    if (!pending) {
        if (alone[0] != '\0')
            ui::DrawBoxButton(Rect{x, y, width, HEIGHT_OF_BUTTON}, alone, highlighted >= 0);
        return;
    }
    float half = (width - 10) / 2;
    ui::DrawBoxButton(Rect{x, y, half, HEIGHT_OF_BUTTON}, "APPLY", highlighted == FIRST_COLUMN);
    ui::DrawBoxButton(Rect{x + half + 10, y, half, HEIGHT_OF_BUTTON}, "RESET", highlighted == SECOND_COLUMN);
}

// One labelled row of the tab in row; the selected one carries the bar.
void DrawAddressRow(const AddressEditor &editor, int index, const Rect &row)
{
    bool selected = editor.row == index;
    if (index == BUTTONS_ROW) {
        DrawButtonRow(row.x, row.y + 2, row.w, "RESTART NETWORK", IsChanged(editor), selected ? editor.column : -1);
        return;
    }
    if (selected && !editor.editing)
        ui::DrawSelectionBar(row);
    float labelX = row.x + 12;
    float labelY = ui::CentreIn(row, ui::GetTextHeight());
    Colour labelColour = selected ? PALE_GREEN : DIM_TEXT;
    if (index == MODE_ROW || index == DEBUGGER_MODE_ROW) {
        bool manual = index == MODE_ROW ? editor.values.manual : editor.debugger.manual;
        ui::DrawText(labelX, labelY, "MODE", labelColour);
        // The pills in the middle of the row's height, their ring's room above and below them.
        const ui::ChoicesOptions pills{.height = row.h - 4, .stillRing = true};
        ui::DrawChoices(GetAddressValueX(row.x), ui::CentreIn(row, ui::GetChoicesHeight(pills)), {"DHCP", "STATIC"},
                        manual ? SECOND_COLUMN : FIRST_COLUMN, selected ? editor.column : -1, pills);
        return;
    }
    bool debugger = index == DEBUGGER_ADDRESS_ROW;
    ui::DrawText(labelX, labelY, debugger ? "ADDRESS" : ADDRESS_LABELS[index - FIRST_ADDRESS_ROW], labelColour);
    if (selected && editor.editing) {
        DrawAddressBox(editor, row);
        return;
    }
    if (debugger) {
        static_cast<void>(DrawAddressValue(editor.debugger.address, row, editor.debugger.manual, selected));
        return;
    }
    // A DNS server is the console's while the DNS servers are set by hand, whatever the address's mode.
    auto address = static_cast<address_settings::Address>(index - FIRST_ADDRESS_ROW);
    bool manual = address_settings::IsDnsServer(address) ? editor.values.manualDns : editor.values.manual;
    float valueEnd = DrawAddressValue(editor.values.addresses[static_cast<size_t>(address)], row, manual, selected);
    if (address == address_settings::Address::PRIMARY_DNS)
        DrawDnsServiceName(editor.values, row, valueEnd);
}

}  // namespace

const std::vector<TitleNode> &GetTitleNodes(const View &view)
{
    return CurrentTitleTree(view).nodes;
}

const titles::Focus &GetTitleFocus(const View &view)
{
    return CurrentTitleTree(view).focus;
}

std::vector<ExitAction> ListExitActions(const View &view)
{
    std::vector<ExitAction> actions;
    if (view.bootManager)
        actions.push_back(ExitAction::BOOT_MANAGER);
    actions.insert(actions.end(), {ExitAction::DASHBOARD, ExitAction::REBOOT, ExitAction::POWER_OFF});
    return actions;
}

const char *GetAddressRowLabel(int row)
{
    if (row == DEBUGGER_ADDRESS_ROW)
        return "DEBUGGER ADDRESS";
    if (row >= FIRST_ADDRESS_ROW && row < FIRST_ADDRESS_ROW + address_settings::ADDRESS_COUNT)
        return ADDRESS_LABELS[row - FIRST_ADDRESS_ROW];
    return "";
}

bool IsAddressRowShown(const AddressEditor &editor, int row)
{
    return editor.showDebugger || (row != DEBUGGER_MODE_ROW && row != DEBUGGER_ADDRESS_ROW);
}

bool IsAddressRowSelectable(const AddressEditor &editor, int row)
{
    if (!IsAddressRowShown(editor, row))
        return false;
    if (row == DEBUGGER_ADDRESS_ROW)
        return editor.debugger.manual;
    // The DNS servers can be typed with a fixed address, and on DHCP while they are set by hand (a Live service's).
    if (row >= FIRST_ADDRESS_ROW && row < FIRST_ADDRESS_ROW + address_settings::ADDRESS_COUNT)
        return editor.values.manual
               || (editor.values.manualDns && address_settings::IsDnsServer(static_cast<address_settings::Address>(row - FIRST_ADDRESS_ROW)));
    return true;
}

live_profiles::Availability GetLiveTabAvailability(const View &view)
{
    return live_profiles::GetTabAvailability(GetLiveAvailability(), view.accountBusyText.c_str());
}

live_profiles::Availability GetLiveAvailability()
{
    // The network's status copied into the same object each time: its text keeps its room.
    static ftp::NetworkStatus network;
    ftp::ReadNetworkStatus(network);
    bool running = network.state == ftp::NetworkState::RUNNING || network.state == ftp::NetworkState::SERVER_FAILED;
    return live_profiles::GetAvailability(
        live_profiles::NetworkFacts{running, network.state == ftp::NetworkState::STOPPED, IsCableOut(), network.manualAddress});
}

std::string DescribeLiveService(const AddressEditor &editor, int row)
{
    const std::vector<live_services::Service> services = ListLiveServices();
    if (row < 0 || row >= static_cast<int>(services.size()))
        return "";
    return live_services::DescribeDetails(services[static_cast<size_t>(row)], row == FindActiveLiveService(editor));
}

int FindActiveLiveService(const AddressEditor &editor)
{
    return live_services::FindService(ListLiveServices(), GetDnsSetting(editor.saved), editor.saved.manual);
}

std::vector<live_services::Service> ListLiveServices()
{
    const settings::DashSettings dashSettings = settings::Get();
    return live_services::ListServices(dashSettings.liveServices, dashSettings.liveServicesListed);
}

std::string FindDnsServiceName(const address_settings::Editable &values)
{
    if (!values.manualDns)
        return "";
    const xodk::network::Ipv4Address &primary = values.addresses[static_cast<size_t>(address_settings::Address::PRIMARY_DNS)];
    return live_services::FindServiceName(ListLiveServices(), xodk::network::FormatAddress(primary));
}

live_services::DnsSetting GetDnsSetting(const address_settings::Editable &values)
{
    return live_services::DnsSetting{values.manualDns,
                                     xodk::network::FormatAddress(values.addresses[static_cast<size_t>(address_settings::Address::PRIMARY_DNS)]),
                                     xodk::network::FormatAddress(values.addresses[static_cast<size_t>(address_settings::Address::SECONDARY_DNS)])};
}

void SetDnsSetting(AddressEditor &editor, const live_services::DnsSetting &setting)
{
    constexpr size_t PRIMARY = static_cast<size_t>(address_settings::Address::PRIMARY_DNS);
    constexpr size_t SECONDARY = static_cast<size_t>(address_settings::Address::SECONDARY_DNS);
    std::optional<xodk::network::Ipv4Address> primary = xodk::network::ParseAddress(setting.primaryDns);
    std::optional<xodk::network::Ipv4Address> secondary = xodk::network::ParseAddress(setting.secondaryDns);
    editor.values.manualDns = setting.manual && primary && secondary;
    editor.values.addresses[PRIMARY] = editor.values.manualDns ? *primary : editor.saved.addresses[PRIMARY];
    editor.values.addresses[SECONDARY] = editor.values.manualDns ? *secondary : editor.saved.addresses[SECONDARY];
}

bool IsWantedOn(const View &view, const extensions::Extension &extension)
{
    auto choice = view.extensionChoices.find(extension.name);
    return choice != view.extensionChoices.end() ? choice->second : extensions::IsEnabled(extension);
}

bool HasExtensionChanges(const View &view, const std::vector<extensions::Extension> &list)
{
    for (const extensions::Extension &extension : list) {
        if (extensions::CanSwitch(extension) && IsWantedOn(view, extension) != extensions::IsEnabled(extension))
            return true;
    }
    return false;
}

namespace {

// Two sections: the FTP server's address (the console's own, which titles use too) and, when oxos_gdb is installed, the
// debugger's; then APPLY and RESET while changes are pending, else RESTART NETWORK.
void DrawAddressTab(const View &view, const Rect &panel)
{
    const AddressEditor &editor = view.address;
    float inner = panel.x + 14;
    float innerWidth = panel.w - 28;
    float sectionHeight = ui::GetSectionHeight();
    float y = panel.y + 6;
    ui::DrawSectionHeading(inner, y, innerWidth, "FTP SERVER");
    y += sectionHeight + 2;
    for (int row = 0; row < ADDRESS_ROW_COUNT; row++) {
        if (!IsAddressRowShown(editor, row))
            continue;
        if (row == DEBUGGER_MODE_ROW) {
            y += 4;
            ui::DrawSectionHeading(inner, y, innerWidth, "DEBUGGER");
            y += sectionHeight + 2;
        }
        // The buttons are taller than a row: a little room above them.
        if (row == BUTTONS_ROW)
            y += 6;
        DrawAddressRow(editor, row, Rect{inner, y, innerWidth, ADDRESS_ROW_HEIGHT});
        y += ADDRESS_ROW_HEIGHT;
    }
}

// The keyboard an address is typed on, over the whole screen (the widgets' modal keyboard: the row's name, the
// address as typed, the keypad; its hints are the legend's), and over it the toast that says why enter did not take
// what was typed.
void DrawAddressKeyboard(const AddressEditor &editor)
{
    ui::DrawModalKeyboard(editor.keyboard, editor.box, false);
    // The toast as flat as the rest: a plate with an edge in its text's colour, no glow.
    const ui::ToastOptions flat{.fillTop = CONTROL_FILL, .edge = AMBER, .text = AMBER, .height = ADDRESS_ROW_HEIGHT - 2, .sidePadding = 10,
                                .cornerRadius = ui::GetTheme().buttonRadius, .hideGlow = true};
    Rect keyboard = ui::PlaceModalKeyboard(editor.keyboard, false).box;
    ui::DrawToast(editor.toast, keyboard.x + keyboard.w / 2, keyboard.y - ui::GetToastHeight(flat) - 6, flat);
}

// --- The EXTENSIONS tab

std::string DescribeExtension(const extensions::Extension &extension, bool reported, Lamp *lamp)
{
    uint32_t state = extension.state;
    bool debugger = extension.name == extensions::DEBUGGER_NAME;
    if ((state & extensions::FAILED) != 0) {
        *lamp = Lamp::FAILED;
        return std::string("FAILED: ") + extensions::DescribeReason(extension.reason);
    }
    if ((state & extensions::LOADED) != 0) {
        *lamp = debugger && (state & extensions::GDB_ATTACHED) == 0 ? Lamp::WAITING : Lamp::ON;
        return "LOADED";
    }
    if ((state & extensions::INSTALLED) == 0) {
        *lamp = Lamp::OFF;
        return "NOT INSTALLED";
    }
    if ((state & extensions::LISTED) == 0) {
        *lamp = Lamp::OFF;
        return "DISABLED, NOT LISTED";
    }
    if ((state & extensions::ENABLED) == 0) {
        *lamp = Lamp::OFF;
        return "DISABLED";
    }
    // Enabled and there: on a kernel that reports nothing more, as far as the files can tell.
    *lamp = reported ? Lamp::WAITING : Lamp::ON;
    return reported ? "ENABLED" : "ENABLED (THIS KERNEL TELLS NO MORE)";
}

// A row of the list: the extension's name and its state under it, a unit closer than two separate lines, in the
// middle of the row's height.
float GetExtensionRowHeight()
{
    return std::max(28.0f, 2 * ui::GetTextHeight() + 1);
}

float GetPairHeight()
{
    return 2 * ui::GetTextHeight() - 1;
}

// What the EXTENSIONS tab shows of the extensions, made again only when the list of extensions changes (not when
// another part of the console's status does, as a drive's free space): a steady frame draws from these and builds no
// strings.
struct ExtensionRows {
    struct Row {
        Lamp lamp = Lamp::OFF;
        std::string name;     // in capitals
        std::string version;  // "V1.2.3", empty when it has none
        std::string detail;   // its state, its own bits and where it is loaded
    };

    bool made = false;
    bool madeReported = false;
    std::vector<extensions::Extension> madeFor;  // the list the rows were made from
    std::string heading;
    std::vector<Row> rows;
};

const ExtensionRows &CurrentExtensionRows(const console_status::ConsoleStatus &console)
{
    static ExtensionRows shown;
    if (shown.made && shown.madeReported == console.extensionsReported && shown.madeFor == console.extensions)
        return shown;
    shown.made = true;
    shown.madeReported = console.extensionsReported;
    shown.madeFor = console.extensions;
    shown.heading = "EXTENSIONS  " + std::to_string(console.extensions.size());
    shown.rows.resize(console.extensions.size());
    for (size_t index = 0; index < console.extensions.size(); index++) {
        const extensions::Extension &extension = console.extensions[index];
        ExtensionRows::Row &row = shown.rows[index];
        std::string stateText = DescribeExtension(extension, console.extensionsReported, &row.lamp);
        row.detail = extension_text::DescribeStatus(stateText, extension);
        // The name is the row's main text: in capitals as the rest of the screen (lower case is small at this size).
        row.name = ui::UpperCase(extension.name);
        row.version = extension.version.empty() ? "" : "V" + ui::UpperCase(extension.version);
    }
    return shown;
}

// The extensions in the kernel's order, each with its lamp, state and ON and OFF radio buttons (not for one whose file
// is missing); APPLY and RESET under them while a radio button differs from oxos_extensions.ini.
void DrawExtensionsTab(const View &view, const console_status::ConsoleStatus &console, const Rect &panel)
{
    constexpr float BUTTONS_H = ROW_H + 4;
    float inner = panel.x + 14;
    float innerWidth = panel.w - 28;
    float textHeight = ui::GetTextHeight();
    const std::vector<extensions::Extension> &list = console.extensions;
    const ExtensionRows &shown = CurrentExtensionRows(console);
    ui::DrawHeading(inner, panel.y + 4, innerWidth, shown.heading);
    float top = panel.y + 6 + ui::GetHeadingHeight() + 4;
    if (list.empty())
        return;
    bool pending = HasExtensionChanges(view, list);
    float bottom = panel.y + panel.h - 8 - (pending ? BUTTONS_H + 10 : 0);
    int count = static_cast<int>(list.size());
    int selected = std::clamp(view.extensionSelected, 0, pending ? count : count - 1);
    // The radio buttons at a row's right: two marks, each with its label and the room after it.
    float radiosWidth = 2 * (ui::GetRadioMarkSize() + 5 + 14) + ui::MeasureText("ON") + ui::MeasureText("OFF");
    ui::ListView rows = ui::BeginList(Rect{inner, top, innerWidth, bottom - top}, count, GetExtensionRowHeight(), selected < count ? selected : -1,
                                      state.extensions);
    for (int index = 0; index < count; index++) {
        if (!ui::IsRowVisible(rows, index))
            continue;
        const extensions::Extension &extension = list[static_cast<size_t>(index)];
        const ExtensionRows::Row &text = shown.rows[static_cast<size_t>(index)];
        // The row stops left of the scrollbar while the list scrolls.
        Rect row = ui::ListRow(rows, index);
        bool rowSelected = index == selected;
        ui::DrawLamp(row.x + 18, row.y + row.h / 2, text.lamp);
        float textX = row.x + 32;
        float radiosX = row.x + row.w - radiosWidth + 10;
        float nameY = ui::CentreIn(row, GetPairHeight());
        float versionRoom = text.version.empty() ? 0 : ui::MeasureText(text.version) + 8;
        // In the text's colour whatever the extension's state; the version beside it and the state under it are dimmer.
        static std::string shortened;
        std::string_view name = ui::ShortenToWidth(text.name, std::max(1.0f, radiosX - textX - versionRoom - 8), 1, shortened);
        ui::DrawText(textX, nameY, name, TEXT);
        if (!text.version.empty())
            ui::DrawText(textX + ui::MeasureText(name) + 8, nameY, text.version, DIM_TEXT);
        bool usable = extensions::CanSwitch(extension);
        bool on = IsWantedOn(view, extension);
        int highlighted = rowSelected && usable ? view.extensionColumn : -1;
        float radioY = ui::CentreIn(row, textHeight);
        float x = ui::DrawRadio(radiosX, radioY, "ON", on, highlighted == FIRST_COLUMN, usable, true);
        ui::DrawRadio(x, radioY, "OFF", !on, highlighted == SECOND_COLUMN, usable, false);
        ui::DrawText(textX, nameY + textHeight - 1, ui::ShortenToWidth(text.detail, radiosX - textX - 8, 1, shortened), ui::GetLampTextColour(text.lamp));
    }
    ui::EndList(rows);
    if (pending)
        DrawButtonRow(inner + 8, bottom + 6, innerWidth - 8, "", true, selected == count ? view.extensionColumn : -1);
}

// --- The XBOX LIVE tab

// What the XBOX LIVE tab shows of the services, made again only when the services (xodk_dash.ini) or the saved DNS
// servers change: a steady frame draws from these and builds no strings.
struct LiveRows {
    struct Row {
        std::string label;   // the service's name, in its own spelling
        std::string reason;  // why it cannot be made active ("NEEDS DHCP"), else empty
        bool usable = true;  // it can be made active: Default cannot with a fixed address, and is drawn dim
    };

    bool made = false;
    uint32_t settingsRevision = 0;
    address_settings::Editable madeForSaved{};     // the settings as saved
    std::vector<live_services::Service> services;  // the rows' services, which the profiles and their actions go by
    std::vector<Row> rows;
    bool fixedAddress = false;  // the saved address is fixed
    int active = -1;      // the row of the active service (the saved DNS servers'), -1 when they are no row's
    std::string custom;   // what the saved DNS servers are while no row is active ("CUSTOM DNS SERVERS"), else empty
};

const LiveRows &CurrentLiveRows(const AddressEditor &editor)
{
    static LiveRows shown;
    uint32_t settingsRevision = settings::GetRevision();
    if (shown.made && shown.settingsRevision == settingsRevision && address_settings::HasSameDns(shown.madeForSaved, editor.saved)
        && shown.fixedAddress == editor.saved.manual)
        return shown;
    shown.made = true;
    shown.settingsRevision = settingsRevision;
    shown.madeForSaved = editor.saved;
    shown.services = ListLiveServices();
    const std::vector<live_services::Service> &services = shown.services;
    const live_services::DnsSetting setting = GetDnsSetting(editor.saved);
    shown.fixedAddress = editor.saved.manual;
    shown.active = live_services::FindService(services, setting, shown.fixedAddress);
    // A fixed address without DNS servers set by hand has none: the network gives them only with DHCP.
    shown.custom = shown.active >= 0 ? "" : setting.manual ? live_services::CUSTOM_LINE : "NO DNS SERVERS";
    shown.rows.resize(services.size());
    for (size_t index = 0; index < services.size(); index++) {
        shown.rows[index].label = services[index].label;
        shown.rows[index].reason = live_services::DescribeReason(services[index], shown.fixedAddress);
        shown.rows[index].usable = live_services::CanChoose(services[index], shown.fixedAddress);
    }
    return shown;
}

// The highlighted service's row, inside the table.
int GetHighlightedService(const View &view, const LiveRows &shown)
{
    return std::clamp(view.liveSelected, 0, std::max(0, static_cast<int>(shown.rows.size()) - 1));
}

bool CanEnableLiveRow(const View &view)
{
    const LiveRows &shown = CurrentLiveRows(view.address);
    int row = GetHighlightedService(view, shown);
    return !shown.rows.empty() && row != shown.active && shown.rows[static_cast<size_t>(row)].usable;
}

const char *GetRegistrationLabel(const View &view)
{
    const LiveRows &shown = CurrentLiveRows(view.address);
    int row = GetHighlightedService(view, shown);
    if (!live_profiles::CanPressRegistration(shown.services, row, shown.active))
        return nullptr;
    const live_services::Service &service = shown.services[static_cast<size_t>(row)];
    return live_profiles::IsRegistered(service, view.registeredDomains) ? live_profiles::UNREGISTER_BUTTON : live_profiles::REGISTER_BUTTON;
}

// The width of text in the theme's font, for live_profiles::FormatProfileRow.
float MeasureRowText(std::string_view text)
{
    return ui::MeasureText(text);
}

// What the profiles panel shows for the highlighted service, made again only when the profiles were read again, the
// services or the active one change, the highlight moves to another service or the rows' width changes (a list that
// starts to scroll): a steady frame draws from these and builds no strings.
struct ProfileRows {
    bool made = false;
    uint32_t profilesRevision = 0;
    uint32_t settingsRevision = 0;
    int service = -1;             // the highlighted service's row
    int active = -1;              // the active service's row
    float width = 0;              // the rows' width the labels are fitted to
    std::vector<int> profiles;    // the listed profiles' places in View::profiles
    std::vector<std::string> labels;  // each one's row: its gamertag, and its domain in brackets where domains are shown
    live_profiles::ActionState actions[live_profiles::ACTION_COUNT];
    bool accountMatches = true;   // what the actions were made for: the console's account against the active service
};

const ProfileRows &CurrentProfileRows(const View &view, float width)
{
    static ProfileRows shown;
    const LiveRows &services = CurrentLiveRows(view.address);
    int service = GetHighlightedService(view, services);
    live_profiles::AccountState account{view.configStatus == live_profiles::ConfigStatus::OK};
    if (shown.made && shown.profilesRevision == view.profilesRevision && shown.settingsRevision == services.settingsRevision && shown.service == service
        && shown.active == services.active && shown.width == width && shown.accountMatches == account.matches)
        return shown;
    shown.accountMatches = account.matches;
    shown.made = true;
    shown.profilesRevision = view.profilesRevision;
    shown.settingsRevision = services.settingsRevision;
    shown.service = service;
    shown.active = services.active;
    shown.width = width;
    shown.profiles = live_profiles::ListServiceProfiles(view.profiles, services.services, service);
    bool domains = live_profiles::ShowsDomains(services.services, service);
    shown.labels.clear();
    for (size_t row = 0; row < shown.profiles.size(); row++) {
        const live_profiles::Profile &profile = view.profiles[static_cast<size_t>(shown.profiles[row])];
        shown.labels.push_back(live_profiles::FormatProfileRow(profile.gamertag, domains ? profile.domain : "", width, MeasureRowText));
    }
    for (int index = 0; index < live_profiles::ACTION_COUNT; index++)
        shown.actions[index] =
            live_profiles::GetActionState(static_cast<live_profiles::Action>(index), services.services, service, services.active, account);
    return shown;
}

// Whether the tab's panels are drawn as in use: DrawLiveTab sets it for the frame from the network's state. Without
// it nothing is highlighted, and the panels are veiled.
bool livePanesEnabled = true;

// The two panels' edge to what is in them, and the profiles panel's actions: their height and the space between two.
constexpr float LIVE_PANE_PADDING = 8;
constexpr float ACTION_BUTTON_HEIGHT = 22;
constexpr float ACTION_BUTTON_GAP = 4;
constexpr float REGISTRATION_BUTTON_HEIGHT = 20;  // inside a service's row
// A service's radio button at its row's left, where a service's text starts after it, and where a profile's row,
// which has no mark, starts its text.
constexpr float LIVE_MARK_X = 8;
constexpr float LIVE_TEXT_X = 28;
constexpr float PROFILE_TEXT_X = 8;

// The width of a profile's row text in a panel whose list does not scroll: the rows' text is fitted to it.
float GetProfileTextWidth(float paneWidth)
{
    return paneWidth - 2 * LIVE_PANE_PADDING - PROFILE_TEXT_X - 4;
}

// The width the profiles panel fitted its rows to when it was drawn last.
float profileTextWidth = 0;

bool IsProfileActionUsable(const View &view)
{
    // With the width the panel draws with, so that the legend's asking does not make the rows again.
    const ProfileRows &shown = CurrentProfileRows(view, profileTextWidth);
    return shown.actions[std::clamp(view.liveProfile.action, 0, live_profiles::ACTION_COUNT - 1)].enabled;
}

// One of the profiles panel's actions, or a button of the profile dialog: a button in the text's font, which a
// friend's row and the narrow panel of a 640-unit screen have room for (a box button's larger font has not). Lit
// while highlighted; one that cannot be pressed is dim, and keeps an edge in the accent while highlighted so the
// highlight stays visible.
void DrawActionButton(const Rect &button, std::string_view label, bool highlighted, bool enabled)
{
    constexpr float RADIUS = 6;
    static std::string shortened;
    std::string_view shown = ui::ShortenToWidth(label, button.w - 4, 1, shortened);
    Colour text = LIGHT_GREEN;
    if (highlighted && enabled) {
        ui::FillRounded(button, RADIUS, GREEN, GREEN);
        text = BACKGROUND;
    } else {
        ui::FillRounded(button, RADIUS, CONTROL_FILL, CONTROL_FILL);
        ui::StrokeRounded(button, RADIUS, 1, highlighted ? PALE_GREEN : PANEL_EDGE);
        if (!enabled)
            text = ui::FadeColour(DIM_TEXT, 0.5f);
    }
    ui::DrawCentredText(button.x + button.w / 2, ui::CentreIn(button, ui::GetTextHeight()), shown, text);
}

// A button that does something or undoes it: REGISTER and LOG IN in green, UNREGISTER and LOG OUT (undoes) in
// orange. Filled with its colour while highlighted; dim when it cannot be pressed.
void DrawSwitchButton(const Rect &button, std::string_view label, bool undoes, bool highlighted, bool enabled)
{
    constexpr float RADIUS = 6;
    static std::string shortened;
    if (!enabled) {
        DrawActionButton(button, label, false, false);
        return;
    }
    Colour edge = undoes ? AMBER : GREEN;
    Colour fill = highlighted ? edge : CONTROL_FILL;
    Colour text = highlighted ? BACKGROUND : undoes ? AMBER : LIGHT_GREEN;
    ui::FillRounded(button, RADIUS, fill, fill);
    ui::StrokeRounded(button, RADIUS, 1, edge);
    ui::DrawCentredText(button.x + button.w / 2, ui::CentreIn(button, ui::GetTextHeight()), ui::ShortenToWidth(label, button.w - 4, 1, shortened), text);
}

// The services panel: each service with one radio button (filled green on the active service, the one the saved DNS
// servers are; an empty grey ring on the others; none filled while the servers set on IP ADDRESS are no service's,
// which a line under the list says), its name and, but for Default, REGISTER or UNREGISTER at its right, dim unless it is the active one; no
// address is on the screen (Y opens a service's details). A row
// that cannot be made active says why at its right, dim. The highlighted row keeps
// its bar while the profiles panel, which lists its profiles, has the focus; its name is then in the accent.
void DrawServicePane(const View &view, const Rect &pane)
{
    bool focused = livePanesEnabled && view.livePane == live_profiles::Pane::SERVICE;
    float inner = pane.x + LIVE_PANE_PADDING;
    float innerWidth = pane.w - 2 * LIVE_PANE_PADDING;
    float textHeight = ui::GetTextHeight();
    const LiveRows &shown = CurrentLiveRows(view.address);
    ui::DrawHeading(inner, pane.y + 4, innerWidth, "XBOX LIVE SERVICE");
    float top = pane.y + 6 + ui::GetHeadingHeight() + 4;
    int count = static_cast<int>(shown.rows.size());
    int highlighted = GetHighlightedService(view, shown);
    // Under the list: the custom servers' line, then the console's account as a section of its own. The list is as
    // tall as its rows; when the panel is too short for them it scrolls, and the section stays in view.
    float headingHeight = ui::GetHeadingHeight();
    float noteHeight = shown.custom.empty() ? 0 : textHeight + 6;
    float available = pane.y + pane.h - LIVE_PANE_PADDING - top;
    const live_profiles::ConsoleAccountLine &account = view.consoleAccount;
    float accountHeight = live_profiles::GetConsoleAccountHeight(headingHeight, textHeight);
    float bottom = top + live_profiles::GetServiceListHeight(count, ROW_H, available, noteHeight, accountHeight);
    float accountTop = bottom + noteHeight;
    ui::ListView rows = ui::BeginList(Rect{inner, top, innerWidth, bottom - top}, count, ROW_H, livePanesEnabled ? highlighted : -1, state.liveServices);
    static std::string shortened;
    for (int index = 0; index < count; index++) {
        if (!ui::IsRowVisible(rows, index))
            continue;
        const LiveRows::Row &text = shown.rows[static_cast<size_t>(index)];
        Rect row = ui::ListRow(rows, index);
        // A row that cannot be made active has its radio button greyed, as an extension without its file.
        ui::DrawRadio(row.x + LIVE_MARK_X, ui::CentreIn(row, textHeight), "", index == shown.active, false, text.usable, true);
        float textX = row.x + LIVE_TEXT_X;
        float nameY = ui::CentreIn(row, textHeight);
        // The button and the reason keep their room at the row's right; the name is shortened into what is left.
        const live_services::Service &service = shown.services[static_cast<size_t>(index)];
        float right = row.x + row.w - 4;
        if (live_profiles::OffersRegistration(service)) {
            right -= live_profiles::REGISTRATION_BUTTON_WIDTH;
            Rect button{right, ui::CentreIn(row, REGISTRATION_BUTTON_HEIGHT), live_profiles::REGISTRATION_BUTTON_WIDTH, REGISTRATION_BUTTON_HEIGHT};
            bool registered = live_profiles::IsRegistered(service, view.registeredDomains);
            DrawSwitchButton(button, ui::Translate(registered ? live_profiles::UNREGISTER_BUTTON : live_profiles::REGISTER_BUTTON), registered,
                             focused && index == highlighted && view.liveOnButton,
                             live_profiles::CanPressRegistration(shown.services, index, shown.active));
            right -= 8;
        }
        float reasonWidth = text.reason.empty() ? 0 : ui::MeasureText(text.reason) + 8;
        float room = std::max(1.0f, right - textX - reasonWidth);
        Colour name = !text.usable ? DIM_TEXT : index == highlighted && !focused && livePanesEnabled ? LIGHT_GREEN : TEXT;
        ui::DrawText(textX, nameY, ui::ShortenToWidth(text.label, room, 1, shortened), name);
        if (!text.reason.empty())
            ui::DrawText(right - ui::MeasureText(text.reason), nameY, text.reason, ui::FadeColour(DIM_TEXT, 0.7f));
    }
    ui::EndList(rows);
    if (!shown.custom.empty())
        ui::DrawText(inner, bottom + 6, ui::ShortenToWidth(shown.custom, innerWidth, 1, shortened), DIM_TEXT);
    // The machine account the console stores, as its service sees it; words in its place are translated.
    ui::DrawHeading(inner, accountTop + 6, innerWidth, ui::Translate(live_profiles::CONSOLE_ACCOUNT_HEADING));
    std::string_view accountText = account.isAccount ? std::string_view(account.text) : ui::Translate(account.text);
    float accountY = accountTop + 6 + headingHeight + 4;
    ui::DrawText(inner, accountY, ui::ShortenToWidth(accountText, innerWidth, 1, shortened), account.isAccount ? TEXT : DIM_TEXT);
}

// The profiles panel, headed REGISTERED GAMERTAGS: the stored users of the highlighted service, each with its
// gamertag (and its domain in brackets, both as stored, in the list of a service without a domain, which mixes
// domains) and whether it has a pass code, or LOGGED IN while it is; under the list ADD and RECOVER, and over them
// why the highlighted one cannot be pressed, where it gives a reason. A on a row opens the profile dialog. The
// highlight shows only while the panel has the focus.
void DrawProfilesPane(const View &view, const Rect &pane)
{
    bool focused = livePanesEnabled && view.livePane == live_profiles::Pane::PROFILES;
    float inner = pane.x + LIVE_PANE_PADDING;
    float innerWidth = pane.w - 2 * LIVE_PANE_PADDING;
    float textHeight = ui::GetTextHeight();
    profileTextWidth = GetProfileTextWidth(pane.w);
    const ProfileRows &shown = CurrentProfileRows(view, profileTextWidth);
    ui::DrawHeading(inner, pane.y + 4, innerWidth, ui::Translate(live_profiles::HEADING));
    float top = pane.y + 6 + ui::GetHeadingHeight() + 4;
    // From the bottom up: the actions, the line that says why one cannot be pressed, the list.
    float buttonsY = pane.y + pane.h - LIVE_PANE_PADDING - ACTION_BUTTON_HEIGHT;
    float hintY = buttonsY - 4 - textHeight;
    float bottom = hintY - 4;
    int count = static_cast<int>(shown.profiles.size());
    live_profiles::Selection selection = live_profiles::ClampSelection(view.liveProfile, count);
    static std::string shortened;
    if (count == 0) {
        ui::DrawCentredText(pane.x + pane.w / 2, top + 8, ui::ShortenToWidth(live_profiles::NO_PROFILES, innerWidth, 1, shortened), DIM_TEXT);
    } else {
        ui::ListView rows = ui::BeginList(Rect{inner, top, innerWidth, bottom - top}, count, GetExtensionRowHeight(),
                                          focused && !selection.onActions ? selection.profile : -1, state.liveProfiles);
        for (int index = 0; index < count; index++) {
            if (!ui::IsRowVisible(rows, index))
                continue;
            const live_profiles::Profile &profile = view.profiles[static_cast<size_t>(shown.profiles[static_cast<size_t>(index)])];
            Rect row = ui::ListRow(rows, index);
            float textX = row.x + PROFILE_TEXT_X;
            // A list that scrolls has narrower rows than the labels were fitted to: the end is then cut by width.
            float room = std::max(1.0f, row.w - PROFILE_TEXT_X - 4);
            bool loggedIn = view.loginUser != 0 && profile.id == view.loginUser;
            float nameY = ui::CentreIn(row, GetPairHeight());
            ui::DrawText(textX, nameY, ui::ShortenToWidth(shown.labels[static_cast<size_t>(index)], room, 1, shortened), TEXT);
            std::string_view detail = profile.verified ? live_profiles::DescribePasscode(profile.requiresPasscode) : "RECORD NOT VALID";
            if (loggedIn)
                detail = ui::Translate(view.loginDone ? live_profiles::LOGGED_IN_TEXT : live_profiles::LOGGING_IN_TEXT);
            ui::DrawText(textX, nameY + textHeight - 1, ui::ShortenToWidth(detail, room, 1, shortened), loggedIn ? LIGHT_GREEN : DIM_TEXT);
        }
        ui::EndList(rows);
    }
    float buttonWidth = (innerWidth - (live_profiles::ACTION_COUNT - 1) * ACTION_BUTTON_GAP) / live_profiles::ACTION_COUNT;
    for (int index = 0; index < live_profiles::ACTION_COUNT; index++) {
        const live_profiles::ActionState &actionState = shown.actions[index];
        bool highlighted = focused && selection.onActions && selection.action == index;
        DrawActionButton(Rect{inner + static_cast<float>(index) * (buttonWidth + ACTION_BUTTON_GAP), buttonsY, buttonWidth, ACTION_BUTTON_HEIGHT},
                         live_profiles::GetActionLabel(static_cast<live_profiles::Action>(index)), highlighted, actionState.enabled);
        // Why the button with the focus cannot be pressed: an action the service has not, in the warning colour and
        // translated; a reason that names a service, as it is.
        if (highlighted && !actionState.enabled) {
            std::string_view hint = actionState.unsupported ? ui::Translate(actionState.hint) : std::string_view(actionState.hint);
            ui::DrawCentredText(pane.x + pane.w / 2, hintY, ui::ShortenToWidth(hint, innerWidth, 1, shortened),
                                actionState.unsupported || actionState.accountBlocked ? AMBER : DIM_TEXT);
        }
    }
}

// The two panels greyed out while the network is not up: a veil in the panels' own colour over each, as a dialog
// veils the tab under it, and why on a plate across the middle.
void DrawLiveVeil(const Rect &services, const Rect &profiles, std::string_view reason)
{
    constexpr float VEIL = 0.65f;
    constexpr float PLATE_HEIGHT = 24;
    for (const Rect &pane : {services, profiles})
        ui::FillRounded(Rect{pane.x + 1, pane.y + 1, pane.w - 2, pane.h - 2}, 7, ui::FadeColour(PANEL_FILL, VEIL), ui::FadeColour(PANEL_FILL, VEIL));
    float left = services.x;
    float width = profiles.x + profiles.w - services.x;
    static std::string shortened;
    std::string_view shown = ui::ShortenToWidth(reason, width - 40, 1, shortened);
    float plateWidth = ui::MeasureText(shown) + 32;
    Rect plate{left + (width - plateWidth) / 2, services.y + (services.h - PLATE_HEIGHT) / 2, plateWidth, PLATE_HEIGHT};
    ui::FillRounded(plate, 6, CONTROL_FILL, CONTROL_FILL);
    ui::StrokeRounded(plate, 6, 1, PANEL_EDGE);
    ui::DrawCentredText(plate.x + plate.w / 2, ui::CentreIn(plate, ui::GetTextHeight()), shown, AMBER);
}

// The tab's panel as two panels side by side, the services left and the highlighted service's profiles right, and
// the line at its foot under both that says whether the console's account is the active service's. While the network is not up
// (no address yet, or no cable) the panels are greyed out and say why.
void DrawLiveTab(const View &view, const Rect &panel)
{
    // The panels are veiled without a network, and with the same veil while the console's account is worked on.
    live_profiles::Availability availability = GetLiveTabAvailability(view);
    livePanesEnabled = availability.enabled;
    float textHeight = ui::GetTextHeight();
    float noteY = panel.y + panel.h - 8 - textHeight;
    live_profiles::Split split = live_profiles::SplitPanel(panel.x, panel.w, PANEL_GAP, PANEL_GAP);
    float top = panel.y + PANEL_GAP;
    float height = noteY - PANEL_GAP - top;
    Rect services{split.leftX, top, split.leftWidth, height};
    Rect profiles{split.rightX, top, split.rightWidth, height};
    static_cast<void>(ui::DrawPanel(services));
    static_cast<void>(ui::DrawPanel(profiles));
    DrawServicePane(view, services);
    DrawProfilesPane(view, profiles);
    if (!availability.enabled)
        DrawLiveVeil(services, profiles, availability.reason);
    // Green when the console's account is the active service's, red when it is another's or cannot be compared; no
    // line when there is nothing to say, and none over panels that are greyed out.
    // The foot line has results alone, and nothing while the panels are veiled: green when the console's account is
    // the active service's, red when it is another's or cannot be compared, and a service that refused the console by
    // name, where the account would only read as not matching. A login at the dash's start that failed comes before both.
    const char *config = availability.enabled ? live_profiles::GetConfigLine(view.configStatus) : nullptr;
    bool refused = availability.enabled && !view.notRegisteredLine.empty() && view.configStatus != live_profiles::ConfigStatus::OK;
    static std::string shortened;
    if (availability.enabled && !view.loginFailure.empty()) {
        ui::DrawCentredText(panel.x + panel.w / 2, noteY, ui::ShortenToWidth(view.loginFailure, panel.w - 28, 1, shortened), RED);
    } else if (refused) {
        ui::DrawCentredText(panel.x + panel.w / 2, noteY, ui::ShortenToWidth(view.notRegisteredLine, panel.w - 28, 1, shortened), RED);
    } else if (config != nullptr) {
        Colour colour = view.configStatus == live_profiles::ConfigStatus::OK ? GREEN : RED;
        ui::DrawCentredText(panel.x + panel.w / 2, noteY, ui::ShortenToWidth(ui::Translate(config), panel.w - 28, 1, shortened), colour);
    }
}

// --- The profile dialog

// The top of the dialog's room, under the logo, the toast and the LIVE status; the room ends over the legend.
constexpr float PROFILE_DIALOG_TOP = 108;
// A row action's height in a friend's row.
constexpr float ROW_ACTION_HEIGHT = 20;

Rect ToRect(const live_friends::Box &box)
{
    return Rect{box.x, box.y, box.width, box.height};
}

// The dialog's left pane: the profile's facts, each one's name dim before its value, and at its foot
// STAY LOGGED IN over LOG IN or LOG OUT and DELETE GAMERTAG, with the reason over them while DELETE cannot be pressed.
void DrawProfileFacts(const ProfileDialog &dialog, const Rect &pane)
{
    float inner = pane.x + live_friends::PANE_PADDING;
    float innerWidth = pane.w - 2 * live_friends::PANE_PADDING;
    float textHeight = ui::GetTextHeight();
    ui::DrawHeading(inner, pane.y + 4, innerWidth, ui::Translate("PROFILE"));
    float buttonY = pane.y + pane.h - live_friends::PANE_PADDING - ACTION_BUTTON_HEIGHT;
    float stayY = buttonY - 7 - textHeight;
    float hintY = stayY - 5 - textHeight;
    float y = pane.y + 6 + ui::GetHeadingHeight() + 4;
    static std::string shortened;
    float labelWidth = 0;
    for (const live_profiles::Fact &fact : dialog.facts)
        labelWidth = std::max(labelWidth, ui::MeasureText(ui::Translate(fact.label)));
    labelWidth = std::min(labelWidth, innerWidth / 2);
    float valueX = inner + labelWidth + 10;
    for (const live_profiles::Fact &fact : dialog.facts) {
        // A pane too short for every fact leaves the last ones out, never draws over what stands at its foot.
        if (y + textHeight > (dialog.deleteState.enabled ? stayY : hintY))
            break;
        ui::DrawText(inner, y, ui::ShortenToWidth(ui::Translate(fact.label), labelWidth, 1, shortened), DIM_TEXT);
        ui::DrawText(valueX, y, ui::ShortenToWidth(fact.value, inner + innerWidth - valueX, 1, shortened), TEXT);
        y += textHeight + 4;
    }
    bool highlighted = dialog.focus.area == live_friends::Area::PROFILE;
    const bool canLogin = dialog.phase != live_friends::Phase::UNAVAILABLE;
    ui::DrawCheckBox(inner, stayY, ui::Translate(dialog.hasPasscode ? live_profiles::STAY_LABEL_PASSCODE : live_profiles::STAY_LABEL), dialog.stays,
                     dialog.focus.area == live_friends::Area::STAY, live_friends::CanStay(dialog.stays, canLogin, dialog.hasPasscode));
    // LOG IN or LOG OUT, then DELETE GAMERTAG in the rest of the foot.
    constexpr float LOGIN_WIDTH = live_profiles::LOGIN_BUTTON_WIDTH;
    bool loggedIn = live_friends::HoldsSignIn(dialog.phase);
    DrawSwitchButton(Rect{inner, buttonY, LOGIN_WIDTH, ACTION_BUTTON_HEIGHT},
                     ui::Translate(loggedIn ? live_profiles::LOGOUT_BUTTON : live_profiles::LOGIN_BUTTON), loggedIn,
                     dialog.focus.area == live_friends::Area::LOGIN, canLogin);
    float deleteX = inner + LOGIN_WIDTH + ACTION_BUTTON_GAP;
    DrawActionButton(Rect{deleteX, buttonY, inner + innerWidth - deleteX, ACTION_BUTTON_HEIGHT}, ui::Translate(live_friends::DELETE_BUTTON), highlighted,
                     dialog.deleteState.enabled);
    if (!dialog.deleteState.enabled)
        ui::DrawCentredText(pane.x + pane.w / 2, hintY, ui::ShortenToWidth(dialog.deleteState.hint, innerWidth, 1, shortened), DIM_TEXT);
}

// A friend's row: the gamertag as the service spells it, the status under it (in the accent for a friend who is
// online; for one in a title "PLAYING" and the title's name from names, or the title ID's hex digits until the title
// is named) and the row's actions at its right, the highlighted one lit. A status too wide for the row is cut with an
// ellipsis; the gamertag has its own line.
void DrawFriendRow(const live_friends::Entry &entry, const live_friends::TitleNames &names, const Rect &row, int highlightedAction)
{
    live_friends::Row described = live_friends::DescribeRow(entry);
    float textHeight = ui::GetTextHeight();
    float actionsWidth = static_cast<float>(described.actionCount) * live_friends::ROW_ACTION_WIDTH
                         + static_cast<float>(described.actionCount - 1) * live_friends::ROW_ACTION_GAP;
    float actionX = row.x + row.w - 4 - actionsWidth;
    float textX = row.x + PROFILE_TEXT_X;
    float room = std::max(1.0f, actionX - 8 - textX);
    float nameY = ui::CentreIn(row, GetPairHeight());
    static std::string shortened;
    std::string_view gamertag(entry.gamertag.data(), static_cast<size_t>(std::ranges::find(entry.gamertag, '\0') - entry.gamertag.begin()));
    ui::DrawText(textX, nameY, ui::ShortenToWidth(gamertag, room, 1, shortened), TEXT);
    std::string_view status = ui::Translate(described.status);
    static std::string playing;
    if (described.playing) {
        char digits[live_friends::TITLE_ID_DIGITS + 1];
        std::string_view title = live_friends::GetTitleName(names, entry.titleName);
        if (title.empty())
            title = live_friends::FormatTitleId(entry.titleId, digits);
        live_friends::FillPattern(status, title, playing);
        status = playing;
    }
    ui::DrawText(textX, nameY + textHeight - 1, ui::ShortenToWidth(status, room, 1, shortened), described.lit ? LIGHT_GREEN : DIM_TEXT);
    for (int index = 0; index < described.actionCount; index++) {
        Rect button{actionX + static_cast<float>(index) * (live_friends::ROW_ACTION_WIDTH + live_friends::ROW_ACTION_GAP),
                    ui::CentreIn(row, ROW_ACTION_HEIGHT), live_friends::ROW_ACTION_WIDTH, ROW_ACTION_HEIGHT};
        DrawActionButton(button, ui::Translate(live_friends::GetRowActionLabel(described.actions[static_cast<size_t>(index)])), index == highlightedAction,
                         true);
    }
}

// A row of the INBOX tab: the user's gamertag with the newest line's time at the right, that line under it, both lit
// while a message of the user is unread.
void DrawConversationRow(const live_messages::Conversation &conversation, const Rect &row, uint64_t now, int minutesFromUtc)
{
    static std::string shortened;
    float textHeight = ui::GetTextHeight();
    float textX = row.x + PROFILE_TEXT_X;
    float right = row.x + row.w - 6;
    float nameY = ui::CentreIn(row, GetPairHeight());
    bool unread = conversation.unreadCount > 0;
    const std::string time = live_messages::FormatTime(conversation.newestTime, now, minutesFromUtc);
    float timeX = right - ui::MeasureText(time);
    ui::DrawText(timeX, nameY, time, DIM_TEXT);
    float nameRoom = std::max(1.0f, timeX - 8 - textX);
    ui::DrawText(textX, nameY, ui::ShortenToWidth(conversation.gamertag, nameRoom, 1, shortened), unread ? LIGHT_GREEN : TEXT);
    ui::AsWrittenScope asWritten;
    ui::DrawText(textX, nameY + textHeight - 1, ui::ShortenToWidth(conversation.preview, std::max(1.0f, right - textX), 1, shortened),
                 unread ? TEXT : DIM_TEXT);
}

// 100 ns since 1601, UTC, as Live's times are.
uint64_t GetLiveTime()
{
    constexpr uint64_t TICKS_TO_1970 = 116'444'736'000'000'000ULL;
    using Ticks100ns = std::chrono::duration<int64_t, std::ratio<1, 10'000'000>>;
    auto sinceEpoch = std::chrono::duration_cast<Ticks100ns>(std::chrono::system_clock::now().time_since_epoch());
    return static_cast<uint64_t>(sinceEpoch.count()) + TICKS_TO_1970;
}

// The INBOX tab: the users with whom there are messages, or why there are none to show, over NEW MESSAGE.
void DrawInbox(const ProfileDialog &dialog, const Rect &list)
{
    const MessagesView &messages = dialog.messages;
    static std::string shortened;
    float centre = list.x + list.w / 2;
    int count = static_cast<int>(messages.conversations.size());
    if (count == 0) {
        const bool failed = !messages.problem.empty();
        std::string_view line = failed            ? std::string_view(messages.problem)
                                : messages.listed ? ui::Translate(live_messages::NO_MESSAGES)
                                                  : ui::Translate(live_messages::LOADING_MESSAGES);
        ui::DrawCentredText(centre, list.y + 8, ui::ShortenToWidth(line, list.w, 1, shortened), failed ? AMBER : DIM_TEXT);
        return;
    }
    bool onRow = dialog.focus.area == live_friends::Area::ROW;
    ui::ListView rows = ui::BeginList(list, count, GetExtensionRowHeight(), onRow ? dialog.focus.row : -1, state.liveInbox);
    uint64_t now = GetLiveTime();
    for (int index = 0; index < count; index++) {
        if (ui::IsRowVisible(rows, index))
            DrawConversationRow(messages.conversations[static_cast<size_t>(index)], ui::ListRow(rows, index), now, messages.minutesFromUtc);
    }
    ui::EndList(rows);
}

// The dialog's right pane, once the profile's friends are listed: the FRIENDS and INBOX tabs with the open one's rows
// and its button.
void DrawTabbedPane(const ProfileDialog &dialog, const Rect &pane)
{
    static std::vector<std::string> labels(2);
    static std::string shortened;
    labels[0].assign(ui::Translate("FRIENDS"));
    labels[1].assign(dialog.messages.inboxTab.empty() ? std::string_view("INBOX") : std::string_view(dialog.messages.inboxTab));
    const bool inbox = dialog.tab == live_messages::PaneTab::INBOX;
    static_cast<void>(ui::DrawTabs(pane, labels, inbox ? 1 : 0, state.friendsTabs));
    const Rect panel = ui::GetTabsPanelArea(pane);
    float inner = panel.x + live_friends::PANE_PADDING;
    float innerWidth = panel.w - 2 * live_friends::PANE_PADDING;
    float textHeight = ui::GetTextHeight();
    float buttonY = panel.y + panel.h - live_friends::PANE_PADDING - ACTION_BUTTON_HEIGHT;
    float statusY = buttonY - 4 - textHeight;
    float top = panel.y + 6;
    const Rect list{inner, top, innerWidth, statusY - 4 - top};
    if (inbox) {
        DrawInbox(dialog, list);
    } else if (dialog.friendCount == 0) {
        ui::DrawCentredText(panel.x + panel.w / 2, top + 8, ui::ShortenToWidth(ui::Translate(live_friends::NO_FRIENDS), innerWidth, 1, shortened), DIM_TEXT);
    } else {
        bool onRow = dialog.focus.area == live_friends::Area::ROW;
        int count = static_cast<int>(dialog.friendCount);
        ui::ListView rows = ui::BeginList(list, count, GetExtensionRowHeight(), onRow ? dialog.focus.row : -1, state.liveFriends);
        for (int index = 0; index < count; index++) {
            if (!ui::IsRowVisible(rows, index))
                continue;
            DrawFriendRow(dialog.friends[static_cast<size_t>(index)], dialog.titleNames, ui::ListRow(rows, index),
                          onRow && index == dialog.focus.row ? dialog.focus.action : -1);
        }
        ui::EndList(rows);
    }
    const char *button = inbox ? live_messages::NEW_MESSAGE_BUTTON : live_friends::GetPaneButton(dialog.phase);
    DrawActionButton(Rect{inner, buttonY, innerWidth, ACTION_BUTTON_HEIGHT}, ui::Translate(button), dialog.focus.area == live_friends::Area::BUTTON, true);
    std::string_view status = inbox ? std::string_view(dialog.messages.status) : ui::Translate(dialog.status);
    ui::DrawCentredText(panel.x + panel.w / 2, statusY, ui::ShortenToWidth(status, innerWidth, 1, shortened), DIM_TEXT);
}

// The dialog's right pane while no friends are listed: the line that says why there are none to show or what the pane waits for
// (with a spinner while it waits, and the pass code's inputs as lamps while they are entered), and the pane's button.
void DrawWaitingPane(const ProfileDialog &dialog, const Rect &pane)
{
    using live_friends::Phase;
    float inner = pane.x + live_friends::PANE_PADDING;
    float innerWidth = pane.w - 2 * live_friends::PANE_PADDING;
    float centre = pane.x + pane.w / 2;
    float textHeight = ui::GetTextHeight();
    ui::DrawHeading(inner, pane.y + 4, innerWidth, ui::Translate("FRIENDS"));
    float top = pane.y + 6 + ui::GetHeadingHeight() + 4;
    float buttonY = pane.y + pane.h - live_friends::PANE_PADDING - ACTION_BUTTON_HEIGHT;
    float statusY = buttonY - 4 - textHeight;
    float bottom = statusY - 4;
    static std::string shortened;
    bool waiting = dialog.phase == Phase::LOGGING_IN || dialog.phase == Phase::LOADING;
    bool failed = dialog.phase == Phase::FAILED;
    float lineY = top + (bottom - top) / 2 - textHeight;
    if (waiting)
        ui::DrawSpinner(centre, lineY - 22, 10, GREEN);
    ui::DrawCentredText(centre, lineY, ui::ShortenToWidth(ui::Translate(dialog.line), innerWidth, 1, shortened), failed ? AMBER : DIM_TEXT);
    ui::DrawCentredText(centre, lineY + textHeight + 2, ui::ShortenToWidth(dialog.detail, innerWidth, 1, shortened), failed ? TEXT : AMBER);
    if (dialog.phase == Phase::ENTERING_PASSCODE) {
        constexpr float LAMP_STEP = 18;
        float first = centre - LAMP_STEP * (static_cast<float>(xodk::live::PASSCODE_INPUTS) - 1) / 2;
        for (size_t index = 0; index < xodk::live::PASSCODE_INPUTS; index++) {
            ui::DrawLamp(first + static_cast<float>(index) * LAMP_STEP, lineY + 2 * textHeight + 14,
                         static_cast<int>(index) < dialog.passcodeInputs ? Lamp::ON : Lamp::OFF);
        }
    }
    if (const char *button = live_friends::GetPaneButton(dialog.phase)) {
        DrawActionButton(Rect{inner, buttonY, innerWidth, ACTION_BUTTON_HEIGHT}, ui::Translate(button), dialog.focus.area == live_friends::Area::BUTTON,
                         true);
        ui::DrawCentredText(centre, statusY, ui::ShortenToWidth(ui::Translate(dialog.status), innerWidth, 1, shortened), DIM_TEXT);
    }
}

// A chat's lines as they are drawn: each one's text wrapped to its bubble and the row's height, made again only when
// the chat or the width changes.
struct ChatRows {
    uint32_t revision = 0;
    float width = 0;
    std::vector<std::vector<std::string>> texts;
    std::vector<float> widths;   // of the bubbles
    std::vector<float> heights;  // of the rows: the bubble, the line under it and the gap to the next
};

constexpr float BUBBLE_PADDING_X = 10;
constexpr float BUBBLE_PADDING_Y = 5;
constexpr float BUBBLE_GAP = 6;

const ChatRows &CurrentChatRows(const MessagesView &messages, float width)
{
    // A bubble leaves a quarter of the width free, which shows whose it is.
    constexpr float MOST_BUBBLE_PART = 0.75f;
    static ChatRows rows;
    if (rows.revision == messages.chatRevision && rows.width == width)
        return rows;
    rows = ChatRows{messages.chatRevision, width, {}, {}, {}};
    float room = width * MOST_BUBBLE_PART - 2 * BUBBLE_PADDING_X;
    for (const live_messages::Line &line : messages.chat) {
        std::vector<std::string> text = ui::WrapToWidth(live_messages::DescribeLine(line), room);
        float widest = 0;
        for (const std::string &part : text)
            widest = std::max(widest, ui::MeasureText(part));
        rows.widths.push_back(std::min(widest, room) + 2 * BUBBLE_PADDING_X);
        rows.heights.push_back(static_cast<float>(text.size() + 1) * ui::GetTextHeight() + 2 * BUBBLE_PADDING_Y + 1 + BUBBLE_GAP);
        rows.texts.push_back(std::move(text));
    }
    return rows;
}

// A line of a chat: its text in a bubble, the own ones in green at the right, an invitation edged in amber, the
// highlighted one ringed; under it when it was sent, or what became of it.
void DrawChatLine(const live_messages::Line &line, const std::vector<std::string> &text, float bubbleWidth, const Rect &row, bool highlighted, uint64_t now,
                  int minutesFromUtc)
{
    constexpr float RADIUS = 8;
    float textHeight = ui::GetTextHeight();
    const bool invite = line.kind == live_messages::Kind::INVITE;
    // The ring reaches a unit out of the bubble, inside the list's clip.
    float x = line.own ? row.x + row.w - bubbleWidth - 2 : row.x + 2;
    const Rect bubble{x, row.y + 2, bubbleWidth, static_cast<float>(text.size()) * textHeight + 2 * BUBBLE_PADDING_Y};
    Colour fill = line.own ? DARK_GREEN : TAB_FILL;
    ui::FillRounded(bubble, RADIUS, fill, fill);
    if (highlighted)
        ui::StrokeRounded(bubble, RADIUS, 2, PALE_GREEN);
    else if (invite)
        ui::StrokeRounded(bubble, RADIUS, 1, AMBER);
    const bool isText = line.kind == live_messages::Kind::TEXT && line.textState == live_messages::TextState::LOADED;
    float y = bubble.y + BUBBLE_PADDING_Y;
    for (const std::string &part : text) {
        ui::DrawText(bubble.x + BUBBLE_PADDING_X, y, part, isText ? TEXT : invite ? AMBER : DIM_TEXT);
        y += textHeight;
    }
    const std::string under = live_messages::DescribeState(line, now, minutesFromUtc);
    float underX = line.own ? bubble.x + bubble.w - 4 - ui::MeasureText(under) : bubble.x + 4;
    ui::DrawText(underX, bubble.y + bubble.h, under, line.own && line.delivery == live_messages::Delivery::FAILED ? RED : DIM_TEXT);
}

// The chat with one user: its lines, the newest in view while the highlight is on WRITE MESSAGE under them.
void DrawChat(const MessagesView &messages, const Rect &page)
{
    static_cast<void>(ui::DrawPanel(page));
    static std::string shortened;
    float inner = page.x + live_friends::PANE_PADDING;
    float innerWidth = page.w - 2 * live_friends::PANE_PADDING;
    float buttonY = page.y + page.h - live_friends::PANE_PADDING - ACTION_BUTTON_HEIGHT;
    float statusY = buttonY - 4 - ui::GetTextHeight();
    const Rect list{inner, page.y + 6, innerWidth, statusY - 4 - (page.y + 6)};
    const int count = static_cast<int>(messages.chat.size());
    const bool onButton = messages.chatFocus.row >= messages.chat.size();
    ui::AsWrittenScope asWritten;
    if (count == 0) {
        ui::DrawCentredText(page.x + page.w / 2, list.y + 8, ui::Translate(live_messages::NO_MESSAGES), DIM_TEXT);
    } else {
        const ChatRows &shown = CurrentChatRows(messages, innerWidth - live_friends::SCROLLBAR_ROOM);
        ui::ListView rows = ui::BeginList(list, shown.heights, onButton ? count - 1 : static_cast<int>(messages.chatFocus.row), state.liveChat, false);
        uint64_t now = GetLiveTime();
        for (int index = 0; index < count; index++) {
            if (!ui::IsRowVisible(rows, index))
                continue;
            const size_t place = static_cast<size_t>(index);
            DrawChatLine(messages.chat[place], shown.texts[place], shown.widths[place], ui::ListRow(rows, index), !onButton && place == messages.chatFocus.row,
                         now, messages.minutesFromUtc);
        }
        ui::EndList(rows);
    }
    ui::DrawCentredText(page.x + page.w / 2, statusY, ui::ShortenToWidth(messages.status, innerWidth, 1, shortened), AMBER);
    DrawActionButton(Rect{inner, buttonY, innerWidth, ACTION_BUTTON_HEIGHT}, ui::Translate(live_messages::WRITE_BUTTON), onButton, true);
}

// The page that writes to several friends: them with check boxes at the left, the message and SEND at the right.
void DrawCompose(const MessagesView &messages, const Rect &left, const Rect &right)
{
    using live_messages::ComposeArea;
    static_cast<void>(ui::DrawPanel(left));
    static_cast<void>(ui::DrawPanel(right));
    const live_messages::Compose &compose = messages.compose;
    static std::string shortened;
    const float textHeight = ui::GetTextHeight();
    const float headingRoom = 6 + ui::GetHeadingHeight() + 4;
    constexpr float PADDING = live_friends::PANE_PADDING;
    float leftWidth = left.w - 2 * PADDING;
    ui::DrawHeading(left.x + PADDING, left.y + 4, leftWidth, ui::Translate("FRIENDS"));
    const Rect list{left.x + PADDING, left.y + headingRoom, leftWidth, left.h - headingRoom - PADDING};
    const int count = static_cast<int>(compose.recipients.size());
    if (count == 0) {
        ui::DrawCentredText(left.x + left.w / 2, list.y + 8, ui::Translate(live_friends::NO_FRIENDS), DIM_TEXT);
    } else {
        const bool onRow = compose.area == ComposeArea::RECIPIENT;
        ui::ListView rows = ui::BeginList(list, count, textHeight + 8, onRow ? static_cast<int>(compose.row) : -1, state.liveRecipients);
        for (int index = 0; index < count; index++) {
            if (!ui::IsRowVisible(rows, index))
                continue;
            const live_messages::Recipient &recipient = compose.recipients[static_cast<size_t>(index)];
            const Rect row = ui::ListRow(rows, index);
            std::string_view gamertag = ui::ShortenToWidth(recipient.gamertag, std::max(1.0f, row.w - PROFILE_TEXT_X - 24), 1, shortened);
            static_cast<void>(ui::DrawCheckBox(row.x + PROFILE_TEXT_X, ui::CentreIn(row, textHeight), gamertag, recipient.ticked,
                                               onRow && static_cast<size_t>(index) == compose.row));
        }
        ui::EndList(rows);
    }
    float inner = right.x + PADDING;
    float innerWidth = right.w - 2 * PADDING;
    ui::DrawHeading(inner, right.y + 4, innerWidth, live_messages::FormatRecipients(compose));
    float buttonY = right.y + right.h - PADDING - ACTION_BUTTON_HEIGHT;
    float hintY = buttonY - 4 - textHeight;
    float lengthY = hintY - 2 - textHeight;
    const Rect box{inner, right.y + headingRoom, innerWidth, lengthY - 4 - (right.y + headingRoom)};
    const bool onText = compose.area == ComposeArea::TEXT;
    ui::FillRounded(box, 6, CONTROL_FILL, CONTROL_FILL);
    ui::StrokeRounded(box, 6, onText ? 2.0f : 1.0f, onText ? PALE_GREEN : PANEL_EDGE);
    {
        ui::AsWrittenScope asWritten;
        const float boxRoom = box.w - 2 * BUBBLE_PADDING_X;
        const size_t mostLines = static_cast<size_t>(std::max(1.0f, (box.h - 2 * BUBBLE_PADDING_Y) / textHeight));
        static std::vector<std::string> lines;
        static std::string wrappedText;
        static float wrappedWidth = 0;
        if (wrappedText != compose.text || wrappedWidth != boxRoom) {
            wrappedText = compose.text;
            wrappedWidth = boxRoom;
            lines = ui::WrapToWidth(compose.text, boxRoom);
        }
        if (compose.text.empty())
            ui::DrawText(box.x + BUBBLE_PADDING_X, box.y + BUBBLE_PADDING_Y, ui::Translate("NO MESSAGE WRITTEN"), DIM_TEXT);
        // A text longer than the box shows its end, where writing goes on.
        const size_t first = lines.size() > mostLines ? lines.size() - mostLines : 0;
        for (size_t index = first; index < lines.size(); index++)
            ui::DrawText(box.x + BUBBLE_PADDING_X, box.y + BUBBLE_PADDING_Y + static_cast<float>(index - first) * textHeight, lines[index], TEXT);
    }
    const std::string length = live_messages::FormatTextLength(compose.text);
    ui::DrawText(box.x + box.w - ui::MeasureText(length), lengthY, length, DIM_TEXT);
    const std::string problem = live_messages::GetComposeProblem(compose);
    const bool onSend = compose.area == ComposeArea::SEND;
    DrawActionButton(Rect{inner, buttonY, innerWidth, ACTION_BUTTON_HEIGHT}, ui::Translate(live_messages::SEND_LABEL), onSend, problem.empty());
    if (!messages.status.empty())
        ui::DrawCentredText(right.x + right.w / 2, hintY, ui::ShortenToWidth(messages.status, innerWidth, 1, shortened), AMBER);
    else if (onSend && !problem.empty())
        ui::DrawCentredText(right.x + right.w / 2, hintY, ui::ShortenToWidth(ui::Translate(problem.c_str()), innerWidth, 1, shortened), DIM_TEXT);
}

// The profile dialog over the screen, which is veiled under it: headed GAMERTAG: and the gamertag, the profile at the left
// and its friends and messages at the right (live_friends::PlaceDialog), or a page of messages in their place.
void DrawProfileDialog(const ProfileDialog &dialog)
{
    constexpr float VEIL = 0.75f;
    constexpr float RADIUS = 8;
    LargerText large = LargeText();
    float titleHeight = large.GetHeight() + 4;
    live_friends::Layout layout = live_friends::PlaceDialog(state.width, PROFILE_DIALOG_TOP, state.hintsY - PANEL_GAP, titleHeight);
    Rect frame = ToRect(layout.frame);
    ui::FillDown(Rect{0, 0, state.width, HEIGHT}, ui::FadeColour(BACKGROUND, VEIL), ui::FadeColour(BACKGROUND, VEIL));
    ui::FillRounded(frame, RADIUS, PANEL_FILL, PANEL_FILL);
    ui::StrokeRounded(frame, RADIUS, 1, GREEN);
    static std::string shortened;
    std::string_view heading = dialog.heading;
    if (dialog.messages.page == MessagePage::CHAT)
        heading = dialog.messages.chatHeading;
    else if (dialog.messages.page == MessagePage::COMPOSE)
        heading = ui::Translate(live_messages::NEW_MESSAGE_BUTTON);
    std::string_view title = large.font ? ui::ShortenToWidth(heading, frame.w - 24, 1, *large.font, shortened)
                                        : ui::ShortenToWidth(heading, frame.w - 24, large.scale, shortened);
    large.Draw(frame.x + (frame.w - large.Measure(title)) / 2, frame.y + live_friends::PANE_PADDING, title, LIGHT_GREEN);
    Rect profile = ToRect(layout.profile);
    Rect friends = ToRect(layout.friends);
    if (dialog.messages.page != MessagePage::NONE) {
        const Rect page{profile.x, profile.y, friends.x + friends.w - profile.x, profile.h};
        if (dialog.messages.page == MessagePage::CHAT)
            DrawChat(dialog.messages, page);
        else
            DrawCompose(dialog.messages, profile, friends);
        return;
    }
    static_cast<void>(ui::DrawPanel(profile));
    DrawProfileFacts(dialog, profile);
    if (dialog.phase != live_friends::Phase::READY) {
        static_cast<void>(ui::DrawPanel(friends));
        DrawWaitingPane(dialog, friends);
    } else {
        DrawTabbedPane(dialog, friends);
    }
}

// --- The ACTIVITY LOG and EXIT tabs

void DrawLogTab(const View &view, const Rect &panel)
{
    char heading[64];
    unsigned lineCount = static_cast<unsigned>(GetLogLineCount());
    std::string_view headingText = view.logScroll > 0 ? Format(heading, "ACTIVITY  %u LINES  (%u BACK)", lineCount, static_cast<unsigned>(view.logScroll))
                                                      : Format(heading, "ACTIVITY  %u LINES", lineCount);
    ui::DrawHeading(panel.x + 12, panel.y + 4, panel.w - 24, headingText);
    float lineHeight = ui::GetTextHeight();
    float top = panel.y + 6 + ui::GetHeadingHeight() + 4;
    state.logLinesShown = static_cast<size_t>((panel.y + panel.h - 8 - top) / lineHeight);
    // The lines shown, read again into the same list only when the log, the scroll or the room changes.
    static std::vector<LogLine> lines;
    static uint32_t readAtChange = 0;
    static size_t readScroll = 0;
    static size_t readCount = 0;
    static bool read = false;
    uint32_t change = GetChangeCount();
    if (!read || readAtChange != change || readScroll != view.logScroll || readCount != state.logLinesShown) {
        ReadLogLines(state.logLinesShown, view.logScroll, lines);
        read = true;
        readAtChange = change;
        readScroll = view.logScroll;
        readCount = state.logLinesShown;
    }
    // The lines' text starts after the widest time of day.
    float timeWidth = ui::MeasureText("00:00:00") + 10;
    float y = top;
    static std::string shortened;
    for (const LogLine &line : lines) {
        ui::DrawText(panel.x + 12, y, line.time, QUIET_GREEN);
        ui::DrawText(panel.x + 12 + timeWidth, y, ui::ShortenToWidth(line.text, panel.w - 24 - timeWidth, 1, shortened), ColourOf(line.kind));
        y += lineHeight;
    }
}

// The EXIT tab's buttons as a menu, the selected one lit. The labels are kept and made again when the actions change.
void DrawExitTab(const View &view, const Rect &panel)
{
    static std::vector<std::string> labels;
    static bool madeWithBootManager = false;
    if (labels.empty() || madeWithBootManager != view.bootManager) {
        labels.clear();
        for (ExitAction action : ListExitActions(view))
            labels.push_back(ExitActionName(action));
        madeWithBootManager = view.bootManager;
    }
    ui::MenuState menu{view.exitSelected};
    ui::DrawMenu(Rect{panel.x + 30, panel.y + 12, panel.w - 60, panel.h - 24}, labels, menu, 36);
}

// A launch: the screen fades to black and says what starts, leaving the line on black as the last frame the title
// starts from (or plays its transition from).
void DrawStarting(const View &view, float t)
{
    float since = t - state.launchingSince;
    Colour dark = ui::MakeColour(0, ui::SmoothStep(since / 0.7f));
    ui::FillDown(Rect{0, 0, state.width, HEIGHT}, dark, dark);
    static std::string capitals;
    std::string_view text = ui::UpperCase(view.message, capitals);
    // In the large font where the line fits the screen, else in the text's.
    LargerText large = LargeText();
    Colour colour = ui::FadeColour(LIGHT_GREEN, ui::SmoothStep(since / 0.2f));
    if (large.Measure(text) <= state.width - 40) {
        large.Draw((state.width - large.Measure(text)) / 2, (HEIGHT - large.GetHeight()) / 2, text, colour);
        return;
    }
    static std::string shortened;
    ui::DrawCentredText(state.width / 2, (HEIGHT - ui::GetTextHeight()) / 2, ui::ShortenToWidth(text, state.width - 40, 1, shortened), colour);
}

// The logo drawn at the screen's resolution, so it stays sharp at 720p.
void MakeLogo(int outputHeight)
{
    bool large = outputHeight > static_cast<int>(HEIGHT);
    xodk::graphics::image::Image image;
    xodk::graphics::image::LoadResult loaded = large ? xodk::graphics::image::LoadFromMemory(LOGO_720, sizeof(LOGO_720), &image)
                                                     : xodk::graphics::image::LoadFromMemory(LOGO_480, sizeof(LOGO_480), &image);
    if (loaded != xodk::graphics::image::LoadResult::SUCCESS) {
        Log(LogKind::WARNING, "logo: %s", xodk::graphics::image::DescribeLoadResult(loaded));
        return;
    }
    state.logo = canvas::CreateTexture(static_cast<int>(image.width), static_cast<int>(image.height), image.pixels.data(), canvas::Filter::LINEAR);
    if (state.logo == nullptr)
        Log(LogKind::WARNING, "logo: no memory for it");
}

}  // namespace

// --- Opening and closing

bool Open()
{
    if (!ui::Open(DashTheme()))
        return false;
    state.open = true;
    state.width = ui::GetScreenArea().w;
    LoadFonts();
    // The legend at the screen's foot; the card and the tabs between the address panel and the legend.
    state.hintsY = HEIGHT - MARGIN - ui::GetHintsHeight();
    state.panelBottom = state.hintsY - PANEL_GAP;
    state.tabsY = ADDRESS_PANEL_Y + GetAddressPanelHeight() + PANEL_GAP;
    MakeLogo(canvas::GetOutputHeight());
    Log(LogKind::INFO, "screen: %d x %d", canvas::GetOutputWidth(), canvas::GetOutputHeight());
    return true;
}

uint32_t GetTitlePictureSide()
{
    // ui::DrawTree draws a row's picture 2 units lower than the row, whose height is the theme's.
    constexpr uint32_t SMALLEST_SIDE = 16;
    constexpr uint32_t LARGEST_SIDE = 128;
    if (!state.open)
        return titles::DEFAULT_PICTURE_SIDE;
    float units = ui::GetTheme().treeRowHeight > 0 ? ui::GetTheme().treeRowHeight : ui::TREE_ROW_HEIGHT;
    float pixels = (units - 2) * canvas::GetPixelsPerLogicalUnit().y;
    return std::bit_ceil(std::clamp(static_cast<uint32_t>(std::ceil(pixels)), SMALLEST_SIDE, LARGEST_SIDE));
}

bool AddTitlePicture(const View &view, int title, const titles::TitlePicture &picture)
{
    TitleTree &tree = titleTree;
    static_cast<void>(CurrentTitleTree(view));
    bool wanted = std::find(tree.wantedPictures.begin(), tree.wantedPictures.end(), title) != tree.wantedPictures.end();
    if (!state.open || !wanted || titles::FindPictureSlot(state.pictureSlots, title) >= 0)
        return true;
    bool whole = picture.pixels.size() == static_cast<size_t>(picture.width) * picture.height && !picture.pixels.empty();
    int slot = whole ? titles::TakePictureSlot(&state.pictureSlots, title) : -1;
    if (slot < 0) {
        if (!whole)
            Log(LogKind::WARNING, "title picture: not a whole picture");
        return whole;
    }
    // The slot's texture from the picture it held before is written over when it has this picture's size (no row shows
    // it now, and nothing was drawn since the last frame went out: the main loop steps the list before it draws).
    canvas::Texture *&texture = state.pictureTextures[static_cast<size_t>(slot)];
    int width = static_cast<int>(picture.width);
    int height = static_cast<int>(picture.height);
    bool fits = texture != nullptr && canvas::GetTextureWidth(texture) == width && canvas::GetTextureHeight(texture) == height;
    if (!fits || !canvas::UpdateTexture(texture, picture.pixels.data())) {
        canvas::DestroyTexture(texture);
        texture = canvas::CreateTexture(width, height, picture.pixels.data(), canvas::Filter::LINEAR);
    }
    if (texture == nullptr) {
        // The slot is free again; the title's picture is not asked for again (the caller marks it).
        state.pictureSlots.titles[slot] = -1;
        state.pictureSlots.used--;
        Log(LogKind::WARNING, "title picture: no texture for it");
        return false;
    }
    tree.focusStale = true;
    return true;
}

void DropTitlePictures()
{
    for (canvas::Texture *&texture : state.pictureTextures) {
        canvas::DestroyTexture(texture);
        texture = nullptr;
    }
    titles::ClearPictureSlots(&state.pictureSlots);
    titleTree.made = false;
}

void Close()
{
    canvas::DestroyTexture(state.logo);
    state.logo = nullptr;
    // The titles' pictures go with the canvas.
    DropTitlePictures();
    // The canvas frees the fonts as it closes.
    state.mediumFont.reset();
    state.largeFont.reset();
    ui::Close();
    state.open = false;
}

bool IsOpen()
{
    return state.open;
}

float GetNoticeTextWidth(const View &view)
{
    Rect tabPanel = TabPanel();
    live_friends::Box area = live_friends::GetQuestionArea(view.profileDialog.open, live_friends::Box{0, 0, state.width, HEIGHT},
                                                           live_friends::Box{tabPanel.x, tabPanel.y, tabPanel.w, tabPanel.h});
    return ui::GetDialogTextWidth(Rect{area.x, area.y, area.width, area.height});
}

float MeasureNoticeText(std::string_view text)
{
    return ui::MeasureText(text);
}

size_t GetLogLinesShown()
{
    return state.logLinesShown;
}

// --- Drawing

void Draw(const View &view)
{
    if (!IsOpen())
        return;
    ui::BeginFrame();
    float t = ui::GetTime();
    if (view.tab != state.lastTab) {
        state.lastTab = view.tab;
        state.tabSince = t;
    }
    if (view.launching && !state.wasLaunching)
        state.launchingSince = t;
    state.wasLaunching = view.launching;
    DrawLogo(t);
    // The console's status, copied again only when it changed.
    static console_status::ConsoleStatus console;
    static uint32_t consoleRevision = 0;
    static bool consoleRead = false;
    uint32_t revision = console_status::GetRevision();
    if (!consoleRead || revision != consoleRevision) {
        console_status::Read(console);
        consoleRevision = revision;
        consoleRead = true;
    }
    DrawSubtitle(console, t);
    Rect panel = DrawTabs(view).rect;
    DrawCard(view, console, ui::SmoothStep((t - 0.15f) / 0.45f));
    {
        // A tab's contents stay inside its panel's edge, also while they slide in.
        ui::ClipScope clip(Rect{panel.x + 1, panel.y + 1, panel.w - 2, panel.h - 2});
        if (view.tab == Tab::TITLES)
            DrawBuilds(view, panel, ui::SmoothStep((t - state.tabSince) / 0.3f));
        else if (view.tab == Tab::LIVE)
            DrawLiveTab(view, panel);
        else if (view.tab == Tab::ADDRESS)
            DrawAddressTab(view, panel);
        else if (view.tab == Tab::EXTENSIONS)
            DrawExtensionsTab(view, console, panel);
        else if (view.tab == Tab::LOG)
            DrawLogTab(view, panel);
        else
            DrawExitTab(view, panel);
    }
    if (view.tab == Tab::ADDRESS && view.address.editing)
        DrawAddressKeyboard(view.address);
    if (view.profileDialog.open)
        DrawProfileDialog(view.profileDialog);
    // Over the dialog's veil, which dims the logo.
    DrawLoginStatus(view);
    if (view.page.open) {
        state.page.selected = view.page.selected;
        ui::DrawFormPage(view.page.title, view.page.fields, state.page, view.page.line,
                         view.page.lineIsHint ? ui::FormLine::HINT : ui::FormLine::REASON);
    }
    if (view.entry.open)
        ui::DrawModalKeyboard(view.entry.keyboard, view.entry.box, false);
    if (view.tab == Tab::TITLES && view.confirmingDelete)
        DrawDeleteConfirmation(view);
    if (!view.question.empty())
        DrawQuestion(view);
    DrawLegend(view);
    DrawLoginToast(view);
    if (view.launching)
        DrawStarting(view, t);
    ui::EndFrame();
}

}  // namespace dash::screen
