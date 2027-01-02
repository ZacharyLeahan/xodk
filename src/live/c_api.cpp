// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The live area's C API (include/xodk/live/*.h): each function is one call into its C++ twin (docs/cpp_style.md
// section 8). The C enumerations carry the C++ ones' values and the structures without a pointer or an optional field
// the C++ ones' layouts, checked here; the others are copied field by field.

#include <bit>
#include <cstddef>
#include <cstring>
#include <span>
#include <string_view>
#include <xodk/live/friends.h>
#include <xodk/live/friends.hpp>
#include <xodk/live/messages.h>
#include <xodk/live/messages.hpp>
#include <xodk/live/live.h>
#include <xodk/live/live.hpp>
#include <xodk/live/profiles.h>
#include <xodk/live/profiles.hpp>
#include <xodk/live/registration.h>
#include <xodk/live/registration.hpp>
#include <xodk/live/sessions.h>
#include <xodk/live/sessions.hpp>
#include <xodk/live/statistics.h>
#include <xodk/live/statistics.hpp>

using namespace xodk::live;

static_assert(XODK_LIVE_FAILED == static_cast<int>(Result::FAILED) && XODK_LIVE_WRONG_PASSCODE == static_cast<int>(Result::WRONG_PASSCODE));
static_assert(XODK_LIVE_NOT_IN_LIST == static_cast<int>(Result::NOT_IN_LIST) && XODK_LIVE_ALREADY_IN_LIST == static_cast<int>(Result::ALREADY_IN_LIST));
static_assert(XODK_LIVE_NO_FREE_SLOT == static_cast<int>(Result::NO_FREE_SLOT) && XODK_LIVE_STORAGE_FAILED == static_cast<int>(Result::STORAGE_FAILED));
static_assert(XODK_LIVE_CANCELLED == static_cast<int>(Result::CANCELLED) && XODK_LIVE_INVALID_REPLY == static_cast<int>(Result::INVALID_REPLY));
static_assert(XODK_LIVE_CONSOLE_NOT_REGISTERED == static_cast<int>(Result::CONSOLE_NOT_REGISTERED));
static_assert(XODK_LIVE_CONSOLE_KEYS_REFUSED == static_cast<int>(Result::CONSOLE_KEYS_REFUSED));
static_assert(XODK_LIVE_KEY_REFUSED == static_cast<int>(Result::KEY_REFUSED));
static_assert(XODK_LIVE_NO_CONSOLE_CREDENTIALS == static_cast<int>(Result::NO_CONSOLE_CREDENTIALS));
static_assert(XODK_LIVE_FIELD_REFUSED == static_cast<int>(Result::FIELD_REFUSED));
static_assert(XODK_LIVE_CLOCK_SKEW == static_cast<int>(Result::CLOCK_SKEW));
static_assert(XODK_LIVE_EVENT_REGISTRATION_REQUEST_DONE == static_cast<int>(EventKind::REGISTRATION_REQUEST_DONE));
static_assert(XODK_LIVE_EVENT_PROFILE_REQUEST_DONE == static_cast<int>(EventKind::PROFILE_REQUEST_DONE));
static_assert(XODK_LIVE_EVENT_CONSOLE_ACCOUNT_REQUEST_DONE == static_cast<int>(EventKind::CONSOLE_ACCOUNT_REQUEST_DONE));
static_assert(XODK_LIVE_MAX_GAMERTAG_NAMES == MAX_GAMERTAG_NAMES && XODK_LIVE_GAMERTAG_NAME_BYTES == sizeof(GamertagName));
static_assert(XODK_LIVE_SERVICE_PRESENCE == static_cast<int>(Service::PRESENCE));
static_assert(XODK_LIVE_OUT_OF_MEMORY == static_cast<int>(Result::OUT_OF_MEMORY) && XODK_LIVE_THROTTLED == static_cast<int>(Result::THROTTLED));
static_assert(XODK_LIVE_PORT_COUNT == PORT_COUNT && XODK_LIVE_MAX_STORED_USERS == MAX_STORED_USERS && XODK_LIVE_GAMERTAG_BYTES == GAMERTAG_BYTES);
static_assert(XODK_LIVE_PASSCODE_INPUTS == PASSCODE_INPUTS && XODK_LIVE_MAX_STATE_DATA_BYTES == MAX_STATE_DATA_BYTES);
static_assert(XODK_LIVE_MAX_WAITING_EVENTS == MAX_WAITING_EVENTS);
static_assert(XODK_LIVE_PASSCODE_RIGHT_TRIGGER == static_cast<int>(PasscodeInput::RIGHT_TRIGGER));
static_assert(XODK_LIVE_PASSCODE_Y == static_cast<int>(PasscodeInput::Y));
static_assert(XODK_LIVE_SERVICE_STATISTICS == static_cast<int>(Service::STATISTICS));
static_assert(XODK_LIVE_SIGN_IN_FAILED == static_cast<int>(SignInState::FAILED) && XODK_LIVE_SIGNED_IN == static_cast<int>(SignInState::SIGNED_IN));
static_assert(XODK_LIVE_NAT_STRICT == static_cast<int>(NATType::STRICT));
static_assert(XODK_LIVE_EVENT_STATISTICS_DONE == static_cast<int>(EventKind::STATISTICS_DONE));
static_assert(XODK_LIVE_EVENT_HOSTED_SESSION_LOST == static_cast<int>(EventKind::HOSTED_SESSION_LOST));
static_assert(XODK_LIVE_EVENT_GAMERTAG_REQUEST_DONE == static_cast<int>(EventKind::GAMERTAG_REQUEST_DONE));
static_assert(XODK_LIVE_KEY_EXCHANGE_FAILED == static_cast<int>(KeyExchangeOutcome::FAILED));
static_assert(XODK_LIVE_KEY_EXCHANGE_WRONG_KEY == static_cast<int>(KeyExchangeOutcome::WRONG_KEY));
static_assert(XODK_LIVE_EVENT_CONSOLE_LOST == static_cast<int>(EventKind::CONSOLE_LOST));
static_assert(XODK_LIVE_LOG_STEPS == static_cast<int>(LogLevel::STEPS));
static_assert(sizeof(xodk_live_stored_user) == sizeof(StoredUser));
static_assert(offsetof(xodk_live_stored_user, requires_passcode) == offsetof(StoredUser, requiresPasscode));
static_assert(XODK_LIVE_DOMAIN_BYTES == DOMAIN_BYTES && XODK_LIVE_REALM_BYTES == REALM_BYTES);
static_assert(sizeof(xodk_live_stored_user_details) == sizeof(StoredUserDetails));
static_assert(offsetof(xodk_live_stored_user_details, realm) == offsetof(StoredUserDetails, realm));
static_assert(offsetof(xodk_live_stored_user_details, last_sign_in_time) == offsetof(StoredUserDetails, lastSignInTime));
static_assert(sizeof(xodk_live_signed_in_user) == sizeof(SignedInUser));
static_assert(offsetof(xodk_live_signed_in_user, guest_number) == offsetof(SignedInUser, guestNumber));
static_assert(offsetof(xodk_live_signed_in_user, needs_account_management) == offsetof(SignedInUser, needsAccountManagement));
static_assert(offsetof(xodk_live_signed_in_user, service_code) == offsetof(SignedInUser, serviceCode));
static_assert(sizeof(xodk_live_connection_info) == sizeof(ConnectionInfo));
static_assert(offsetof(xodk_live_connection_info, upstream_limit_bits_per_second) == offsetof(ConnectionInfo, upstreamLimitBitsPerSecond));
static_assert(sizeof(xodk_live_diagnostics) == sizeof(Diagnostics));
static_assert(offsetof(xodk_live_diagnostics, ticket_server_error) == offsetof(Diagnostics, ticketServerError));
static_assert(offsetof(xodk_live_diagnostics, last_key_exchange) == offsetof(Diagnostics, lastKeyExchange));
static_assert(offsetof(xodk_live_diagnostics, longest_network_wait_microseconds) == offsetof(Diagnostics, longestNetworkWaitMicroseconds));
static_assert(offsetof(xodk_live_diagnostics, network_stack_bytes) == offsetof(Diagnostics, networkStackBytes));
static_assert(offsetof(xodk_live_diagnostics, ignored_ticket_server_error_code) == offsetof(Diagnostics, ignoredTicketServerErrorCode));
static_assert(offsetof(xodk_live_diagnostics, clock_skew_seconds) == offsetof(Diagnostics, clockSkewSeconds));
static_assert(offsetof(xodk_live_diagnostics, clock_corrected) == offsetof(Diagnostics, clockCorrected));
static_assert(offsetof(xodk_live_diagnostics, machine_account_recovery_tried) == offsetof(Diagnostics, machineAccountRecoveryTried));
static_assert(offsetof(xodk_live_diagnostics, machine_account_copies_tried) == offsetof(Diagnostics, machineAccountCopiesTried));
static_assert(offsetof(xodk_live_diagnostics, ticket_replies_not_understood) == offsetof(Diagnostics, ticketRepliesNotUnderstood));
static_assert(offsetof(xodk_live_diagnostics, machine_account_domain) == offsetof(Diagnostics, machineAccountDomain));
static_assert(sizeof(xodk_live_session_id) == sizeof(SessionId));
static_assert(sizeof(xodk_live_session_key) == sizeof(SessionKey) && sizeof(xodk_live_console_address) == sizeof(ConsoleAddress));
static_assert(sizeof(xodk_live_session) == sizeof(Session) && offsetof(xodk_live_session, key) == offsetof(Session, key));
static_assert(sizeof(xodk_live_session_slots) == sizeof(SessionSlots));
static_assert(offsetof(xodk_live_session_slots, private_filled) == offsetof(SessionSlots, privateFilled));
static_assert(offsetof(xodk_live_session_slots, public_filled) == offsetof(SessionSlots, publicFilled));
static_assert(sizeof(xodk_live_search_result) == sizeof(SearchResult));
static_assert(offsetof(xodk_live_search_result, host) == offsetof(SearchResult, host));
static_assert(offsetof(xodk_live_search_result, attribute_count) == offsetof(SearchResult, attributeCount));
static_assert(sizeof(xodk_live_quality_target) == sizeof(QualityTarget) && offsetof(xodk_live_quality_target, key) == offsetof(QualityTarget, key));
static_assert(XODK_LIVE_ATTRIBUTE_NONE == static_cast<int>(AttributeKind::NONE) && XODK_LIVE_ATTRIBUTE_BLOB == static_cast<int>(AttributeKind::BLOB));
static_assert(XODK_LIVE_ATTRIBUTE_ID(XODK_LIVE_ATTRIBUTE_TEXT, 7) == MakeAttributeId(AttributeKind::TEXT, 7));
static_assert(XODK_LIVE_ATTRIBUTE_ID(XODK_LIVE_ATTRIBUTE_BLOB, 0xFFFF) == MakeAttributeId(AttributeKind::BLOB, 0xFFFF));
static_assert(XODK_LIVE_ATTRIBUTE_ID(XODK_LIVE_ATTRIBUTE_NONE, 0) == MakeAttributeId(AttributeKind::NONE, 0));
static_assert(XODK_LIVE_ATTRIBUTE_ID(XODK_LIVE_ATTRIBUTE_INTEGER, 3) == MakeAttributeId(AttributeKind::INTEGER, 3));
static_assert(XODK_LIVE_MAX_ATTRIBUTES == MAX_ATTRIBUTES && XODK_LIVE_MAX_ATTRIBUTE_TEXT_BYTES == MAX_ATTRIBUTE_TEXT_BYTES);
static_assert(XODK_LIVE_MAX_ATTRIBUTE_BLOB_BYTES == MAX_ATTRIBUTE_BLOB_BYTES && XODK_LIVE_MAX_HOSTED_SESSIONS == MAX_HOSTED_SESSIONS);
static_assert(XODK_LIVE_MAX_SEARCH_RESULTS == MAX_SEARCH_RESULTS && XODK_LIVE_MIN_SEARCH_REPLY_BYTES == MIN_SEARCH_REPLY_BYTES);
static_assert(XODK_LIVE_MAX_SESSION_KEYS == MAX_SESSION_KEYS && XODK_LIVE_MAX_CONSOLES == MAX_CONSOLES);
static_assert(XODK_LIVE_MAX_DATAGRAM_BYTES == MAX_DATAGRAM_BYTES && XODK_LIVE_MAX_QUALITY_DATA_BYTES == MAX_QUALITY_DATA_BYTES);
static_assert(XODK_LIVE_MAX_QUALITY_TARGETS == MAX_QUALITY_TARGETS && XODK_LIVE_MAX_QUALITY_PROBES == MAX_QUALITY_PROBES);
static_assert(XODK_LIVE_CONNECT_LOST == static_cast<int>(ConnectStatus::LOST) && XODK_LIVE_CONNECT_PENDING == static_cast<int>(ConnectStatus::PENDING));

static_assert(XODK_LIVE_MAX_FRIENDS == MAX_FRIENDS && XODK_LIVE_MAX_MUTED_USERS == MAX_MUTED_USERS);
static_assert(XODK_LIVE_MAX_FRIEND_STATE_DATA_BYTES == MAX_FRIEND_STATE_DATA_BYTES);
static_assert(sizeof(xodk_live_friend) == sizeof(Friend) && offsetof(xodk_live_friend, invite_rejected) == offsetof(Friend, inviteRejected));
static_assert(offsetof(xodk_live_friend, title_id) == offsetof(Friend, titleId) && offsetof(xodk_live_friend, session) == offsetof(Friend, session));
static_assert(offsetof(xodk_live_friend, invite_time) == offsetof(Friend, inviteTime));
static_assert(offsetof(xodk_live_friend, state_data) == offsetof(Friend, stateData));
static_assert(XODK_LIVE_SERVICE_MESSAGES == static_cast<int>(Service::MESSAGES));
static_assert(XODK_LIVE_EVENT_MESSAGES_REQUEST_DONE == static_cast<int>(EventKind::MESSAGES_REQUEST_DONE));
static_assert(XODK_LIVE_MAX_MESSAGES == MAX_MESSAGES && XODK_LIVE_MAX_MESSAGE_RECIPIENTS == MAX_MESSAGE_RECIPIENTS);
static_assert(XODK_LIVE_MAX_MESSAGE_TEXT_UNITS == MAX_MESSAGE_TEXT_UNITS && XODK_LIVE_MESSAGE_TEXT_BYTES == MESSAGE_TEXT_BYTES);
static_assert(XODK_LIVE_MESSAGE_OTHER == static_cast<int>(MessageKind::OTHER) && sizeof(xodk_live_message) == sizeof(Message));
static_assert(offsetof(xodk_live_message, sender) == offsetof(Message, sender) && offsetof(xodk_live_message, title_id) == offsetof(Message, titleId));
static_assert(offsetof(xodk_live_message, sent_time) == offsetof(Message, sentTime) && offsetof(xodk_live_message, read) == offsetof(Message, read));
static_assert(sizeof(xodk_live_accepted_invite) == sizeof(AcceptedInvite));
static_assert(offsetof(xodk_live_accepted_invite, accept_time) == offsetof(AcceptedInvite, acceptTime));
static_assert(offsetof(xodk_live_accepted_invite, guest_numbers) == offsetof(AcceptedInvite, guestNumbers));
static_assert(XODK_LIVE_REQUEST_BLOCK == static_cast<int>(RequestAnswer::BLOCK) && XODK_LIVE_INVITE_DECLINE == static_cast<int>(InviteAnswer::DECLINE));
static_assert(XODK_LIVE_NOTIFICATION_FRIEND_REQUEST == NOTIFICATION_FRIEND_REQUEST && XODK_LIVE_NOTIFICATION_INVITE == NOTIFICATION_INVITE);
static_assert(XODK_LIVE_NOTIFICATION_NEW_INVITE == NOTIFICATION_NEW_INVITE);
static_assert(XODK_LIVE_MAX_STATISTICS_IN_ENTRY == MAX_STATISTICS_IN_ENTRY && XODK_LIVE_MAX_ENTRIES_IN_WRITE == MAX_ENTRIES_IN_WRITE);
static_assert(XODK_LIVE_MAX_ENTRIES_IN_READ == MAX_ENTRIES_IN_READ && XODK_LIVE_MAX_LEADERBOARD_ROWS == MAX_LEADERBOARD_ROWS);
static_assert(XODK_LIVE_STATISTIC_RANK == STATISTIC_RANK && XODK_LIVE_STATISTIC_RATING == STATISTIC_RATING);
static_assert(XODK_LIVE_STATISTIC_LEADERBOARD_SIZE == STATISTIC_LEADERBOARD_SIZE);
static_assert(XODK_LIVE_STATISTIC_REAL == static_cast<int>(StatisticKind::REAL) && XODK_LIVE_STATISTIC_NONE == static_cast<int>(StatisticKind::NONE));
static_assert(sizeof(xodk_live_statistic) == sizeof(Statistic) && offsetof(xodk_live_statistic, kind) == offsetof(Statistic, kind));
static_assert(offsetof(xodk_live_statistic, integer) == offsetof(Statistic, integer) && offsetof(xodk_live_statistic, real) == offsetof(Statistic, real));
static_assert(sizeof(xodk_live_leaderboard_row) == sizeof(LeaderboardRow));
static_assert(offsetof(xodk_live_leaderboard_row, rating) == offsetof(LeaderboardRow, rating));
static_assert(offsetof(xodk_live_leaderboard_row, gamertag) == offsetof(LeaderboardRow, gamertag));

namespace {

// --- The C structures with pointers, as their C++ twins

using StatisticEntries = std::array<StatisticEntry, MAX_ENTRIES_IN_WRITE>;
static_assert(MAX_ENTRIES_IN_READ <= MAX_ENTRIES_IN_WRITE);

// The first MAX_ENTRIES_IN_WRITE entries as C++ ones; none for more than that, which the C++ call refuses as it
// refuses no entry.
std::span<const StatisticEntry> ConvertStatisticEntries(const xodk_live_statistic_entry *entries, size_t count, StatisticEntries *converted)
{
    if (count > MAX_ENTRIES_IN_WRITE)
        return {};
    for (size_t index = 0; index < count; index++) {
        StatisticEntry &entry = (*converted)[index];
        entry.user = entries[index].user;
        entry.leaderboard = entries[index].leaderboard;
        entry.statistics = std::span(reinterpret_cast<const Statistic *>(entries[index].statistics), entries[index].statistic_count);
    }
    return std::span(*converted).first(count);
}

using Attributes = std::array<Attribute, MAX_ATTRIBUTES>;

// The first MAX_ATTRIBUTES attributes as C++ ones; one more than that when there are more, so that the C++ call
// refuses the list as too long.
std::span<const Attribute> ConvertAttributes(const xodk_live_attribute *attributes, size_t count, Attributes *converted)
{
    static const Attribute TOO_MANY[MAX_ATTRIBUTES + 1]{};
    if (count > MAX_ATTRIBUTES)
        return TOO_MANY;
    for (size_t index = 0; index < count; index++) {
        Attribute &attribute = (*converted)[index];
        attribute.id = attributes[index].id;
        attribute.kind = static_cast<AttributeKind>(attributes[index].kind);
        attribute.integer = attributes[index].integer;
        attribute.text = std::string_view(attributes[index].text != nullptr ? attributes[index].text : "", attributes[index].text_bytes);
        attribute.blob = std::span(static_cast<const std::byte *>(attributes[index].blob), attributes[index].blob_bytes);
    }
    return std::span(*converted).first(count);
}

SessionOptions ConvertSessionOptions(const xodk_live_session_options *options, Attributes *attributes)
{
    SessionOptions converted;
    converted.slots = std::bit_cast<SessionSlots>(options->slots);
    converted.attributes = ConvertAttributes(options->attributes, options->attribute_count, attributes);
    return converted;
}

}  // namespace

// --- Results

extern "C" const char *xodk_live_describe_result(xodk_live_result result)
{
    return DescribeResult(static_cast<Result>(result));
}

extern "C" uint32_t xodk_live_get_service_code(void)
{
    return GetServiceCode();
}

// --- Users

extern "C" size_t xodk_live_get_stored_users(xodk_live_stored_user *users, size_t capacity)
{
    return GetStoredUsers(std::span(reinterpret_cast<StoredUser *>(users), capacity));
}

static_assert(sizeof(xodk_live_console_account) == sizeof(ConsoleAccount));
static_assert(offsetof(xodk_live_console_account, domain) == offsetof(ConsoleAccount, domain));

extern "C" xodk_live_result xodk_live_get_console_account(xodk_live_console_account *account)
{
    return static_cast<xodk_live_result>(GetConsoleAccount(reinterpret_cast<ConsoleAccount *>(account)));
}

extern "C" xodk_live_result xodk_live_store_console_account(const xodk_live_new_console_account *account)
{
    if (account == nullptr || account->name == nullptr || account->domain == nullptr || account->realm == nullptr)
        return XODK_LIVE_INVALID_ARGUMENT;
    NewConsoleAccount stored{};
    stored.id = account->id;
    stored.name = account->name;
    stored.domain = account->domain;
    stored.realm = account->realm;
    std::memcpy(stored.key.data(), account->key, stored.key.size());
    Result result = StoreConsoleAccount(stored);
    stored.key.fill(std::byte{0});
    return static_cast<xodk_live_result>(result);
}

extern "C" xodk_live_result xodk_live_start_console_account_request(void)
{
    return static_cast<xodk_live_result>(StartConsoleAccountRequest());
}

extern "C" xodk_live_result xodk_live_get_console_account_request_result(void)
{
    return static_cast<xodk_live_result>(GetConsoleAccountRequestResult());
}

extern "C" void xodk_live_cancel_console_account_request(void)
{
    CancelConsoleAccountRequest();
}

extern "C" xodk_live_result xodk_live_use_console_account(const char *domain)
{
    return static_cast<xodk_live_result>(UseConsoleAccount(domain != nullptr ? std::string_view(domain) : std::string_view()));
}

extern "C" bool xodk_live_has_console_account(const char *domain)
{
    return HasConsoleAccount(domain != nullptr ? std::string_view(domain) : std::string_view());
}

extern "C" xodk_live_result xodk_live_delete_console_account(const char *domain)
{
    return static_cast<xodk_live_result>(DeleteConsoleAccount(domain != nullptr ? std::string_view(domain) : std::string_view()));
}

extern "C" xodk_live_result xodk_live_get_stored_user_details(uint64_t user, xodk_live_stored_user_details *details)
{
    return static_cast<xodk_live_result>(GetStoredUserDetails(user, reinterpret_cast<StoredUserDetails *>(details)));
}

extern "C" xodk_live_result xodk_live_delete_stored_user(uint64_t user)
{
    return static_cast<xodk_live_result>(DeleteStoredUser(user));
}

extern "C" bool xodk_live_check_passcode(uint64_t user, const uint8_t *inputs)
{
    return CheckPasscode(user, std::span<const PasscodeInput, PASSCODE_INPUTS>(reinterpret_cast<const PasscodeInput *>(inputs), PASSCODE_INPUTS));
}

// --- Signing in

extern "C" void xodk_live_sign_in_options_default(xodk_live_sign_in_options *options)
{
    SignInOptions defaults;
    *options = xodk_live_sign_in_options{};
    for (xodk_live_player &player : options->players)
        player.guest_of_port = XODK_LIVE_NO_GUEST;
    options->matchmaking = defaults.matchmaking;
    options->statistics = defaults.statistics;
}

extern "C" void xodk_live_set_service_title(const xodk_live_service_title *title)
{
    if (title == nullptr)
        SetServiceTitle(std::nullopt);
    else
        SetServiceTitle(ServiceTitle{title->id, title->version, title->regions});
}

extern "C" xodk_live_result xodk_live_start_sign_in(const xodk_live_sign_in_options *options)
{
    SignInOptions converted;
    for (size_t port = 0; port < converted.players.size(); port++) {
        const xodk_live_player &player = options->players[port];
        converted.players[port].user = player.user;
        if (player.guest_of_port != XODK_LIVE_NO_GUEST)
            converted.players[port].guestOfPort = player.guest_of_port;
        std::memcpy(converted.players[port].passcode.data(), player.passcode, PASSCODE_INPUTS);
    }
    converted.matchmaking = options->matchmaking;
    converted.statistics = options->statistics;
    return static_cast<xodk_live_result>(StartSignIn(converted));
}

extern "C" xodk_live_sign_in_state xodk_live_update(void)
{
    return static_cast<xodk_live_sign_in_state>(Update());
}

extern "C" xodk_live_sign_in_state xodk_live_get_sign_in_state(void)
{
    return static_cast<xodk_live_sign_in_state>(GetSignInState());
}

extern "C" xodk_live_result xodk_live_get_sign_in_result(void)
{
    return static_cast<xodk_live_result>(GetSignInResult());
}

extern "C" void xodk_live_sign_out(void)
{
    SignOut();
}

extern "C" void xodk_live_shutdown(void)
{
    Shutdown();
}

extern "C" xodk_live_result xodk_live_clear_kept_tickets(void)
{
    return static_cast<xodk_live_result>(ClearKeptTickets());
}

extern "C" xodk_live_result xodk_live_clear_kept_machine_accounts(void)
{
    return static_cast<xodk_live_result>(ClearKeptMachineAccounts());
}

extern "C" void xodk_live_get_user(int port, xodk_live_signed_in_user *user)
{
    *user = std::bit_cast<xodk_live_signed_in_user>(GetUser(port));
}

extern "C" xodk_live_result xodk_live_get_service_status(xodk_live_service service)
{
    return static_cast<xodk_live_result>(GetServiceStatus(static_cast<Service>(service)));
}

// --- What a user is doing

extern "C" xodk_live_result xodk_live_set_user_state(int port, const xodk_live_user_state *state)
{
    UserState converted;
    converted.playing = state->playing;
    converted.joinable = state->joinable;
    converted.voice = state->voice;
    converted.session = std::bit_cast<SessionId>(state->session);
    converted.data = std::span(static_cast<const std::byte *>(state->data), state->data_bytes);
    return static_cast<xodk_live_result>(SetUserState(port, converted));
}

// --- The connection

extern "C" const char *xodk_live_describe_nat_type(xodk_live_nat_type type)
{
    return DescribeNATType(static_cast<NATType>(type));
}

extern "C" xodk_live_nat_type xodk_live_get_nat_type(void)
{
    return static_cast<xodk_live_nat_type>(GetNATType());
}

extern "C" void xodk_live_get_connection_info(xodk_live_connection_info *info)
{
    *info = std::bit_cast<xodk_live_connection_info>(GetConnectionInfo());
}

// --- Events

extern "C" bool xodk_live_next_event(xodk_live_event *event)
{
    Event next;
    if (!NextEvent(&next))
        return false;
    event->kind = static_cast<xodk_live_event_kind>(next.kind);
    event->result = static_cast<xodk_live_result>(next.result);
    event->port = next.port;
    event->lookup = next.lookup;
    event->console = std::bit_cast<xodk_ipv4_address>(next.console);
    event->session = std::bit_cast<xodk_live_session_id>(next.session);
    return true;
}

// --- Diagnostics

extern "C" void xodk_live_set_log_level(xodk_live_log_level level)
{
    SetLogLevel(static_cast<LogLevel>(level));
}

extern "C" const char *xodk_live_describe_key_exchange_outcome(xodk_live_key_exchange_outcome outcome)
{
    return DescribeKeyExchangeOutcome(static_cast<KeyExchangeOutcome>(outcome));
}

extern "C" void xodk_live_get_diagnostics(xodk_live_diagnostics *diagnostics)
{
    *diagnostics = std::bit_cast<xodk_live_diagnostics>(GetDiagnostics());
}

// --- A session and where its consoles are

extern "C" void xodk_live_get_own_console_address(xodk_live_console_address *address)
{
    *address = std::bit_cast<xodk_live_console_address>(GetOwnConsoleAddress());
}

// --- Attributes

extern "C" uint32_t xodk_live_make_attribute_id(xodk_live_attribute_kind kind, uint16_t number)
{
    return MakeAttributeId(static_cast<AttributeKind>(kind), number);
}

// --- Hosting a session

extern "C" xodk_live_result xodk_live_start_create_session(const xodk_live_session_options *options)
{
    Attributes attributes;
    return static_cast<xodk_live_result>(StartCreateSession(ConvertSessionOptions(options, &attributes)));
}

extern "C" xodk_live_result xodk_live_start_update_session(const xodk_live_session_id *session, const xodk_live_session_options *options)
{
    Attributes attributes;
    return static_cast<xodk_live_result>(StartUpdateSession(std::bit_cast<SessionId>(*session), ConvertSessionOptions(options, &attributes)));
}

extern "C" xodk_live_result xodk_live_start_delete_session(const xodk_live_session_id *session)
{
    return static_cast<xodk_live_result>(StartDeleteSession(std::bit_cast<SessionId>(*session)));
}

extern "C" xodk_live_result xodk_live_get_session_request_result(void)
{
    return static_cast<xodk_live_result>(GetSessionRequestResult());
}

extern "C" bool xodk_live_get_hosted_session(xodk_live_session *session)
{
    return GetHostedSession(reinterpret_cast<Session *>(session));
}

// --- Searching

extern "C" void xodk_live_search_options_default(xodk_live_search_options *options)
{
    SearchOptions defaults;
    *options = xodk_live_search_options{};
    options->query = defaults.query;
    options->maximum_results = defaults.maximumResults;
}

extern "C" size_t xodk_live_get_search_reply_bytes(size_t maximum_results, const xodk_live_attribute_kind *returned_kinds, size_t kind_count)
{
    std::array<AttributeKind, MAX_ATTRIBUTES> kinds;
    size_t count = kind_count < kinds.size() ? kind_count : kinds.size();
    for (size_t index = 0; index < count; index++)
        kinds[index] = static_cast<AttributeKind>(returned_kinds[index]);
    return GetSearchReplyBytes(maximum_results, std::span(kinds).first(count));
}

extern "C" xodk_live_result xodk_live_start_search(const xodk_live_search_options *options)
{
    Attributes parameters;
    SearchOptions converted;
    converted.query = options->query;
    converted.parameters = ConvertAttributes(options->parameters, options->parameter_count, &parameters);
    converted.maximumResults = options->maximum_results;
    converted.replyBuffer = std::span(static_cast<std::byte *>(options->reply_buffer), options->reply_buffer_bytes);
    return static_cast<xodk_live_result>(StartSearch(converted));
}

extern "C" xodk_live_result xodk_live_start_find_session(const xodk_live_session_id *session, void *reply_buffer, size_t reply_buffer_bytes)
{
    return static_cast<xodk_live_result>(
        StartFindSession(std::bit_cast<SessionId>(*session), std::span(static_cast<std::byte *>(reply_buffer), reply_buffer_bytes)));
}

extern "C" xodk_live_result xodk_live_get_search_request_result(void)
{
    return static_cast<xodk_live_result>(GetSearchRequestResult());
}

extern "C" size_t xodk_live_get_search_result_count(void)
{
    return GetSearchResultCount();
}

extern "C" bool xodk_live_get_search_result(size_t index, xodk_live_search_result *result)
{
    return GetSearchResult(index, reinterpret_cast<SearchResult *>(result));
}

extern "C" bool xodk_live_get_search_result_attribute(size_t index, size_t attribute_index, xodk_live_attribute *attribute)
{
    Attribute read;
    if (!GetSearchResultAttribute(index, attribute_index, &read))
        return false;
    attribute->id = read.id;
    attribute->kind = static_cast<xodk_live_attribute_kind>(read.kind);
    attribute->integer = read.integer;
    attribute->text = read.text.data();
    attribute->text_bytes = read.text.size();
    attribute->blob = read.blob.data();
    attribute->blob_bytes = read.blob.size();
    return true;
}

// --- A session's key

extern "C" xodk_live_result xodk_live_register_session_key(const xodk_live_session_id *session, const xodk_live_session_key *key)
{
    return static_cast<xodk_live_result>(RegisterSessionKey(std::bit_cast<SessionId>(*session), std::bit_cast<SessionKey>(*key)));
}

extern "C" xodk_live_result xodk_live_unregister_session_key(const xodk_live_session_id *session)
{
    return static_cast<xodk_live_result>(UnregisterSessionKey(std::bit_cast<SessionId>(*session)));
}

// --- Secure addresses

extern "C" xodk_live_result xodk_live_get_secure_address(const xodk_live_console_address *console, const xodk_live_session_id *session,
                                                         xodk_ipv4_address *address)
{
    return static_cast<xodk_live_result>(GetSecureAddress(std::bit_cast<ConsoleAddress>(*console), std::bit_cast<SessionId>(*session),
                                                          reinterpret_cast<xodk::network::Ipv4Address *>(address)));
}

extern "C" xodk_live_result xodk_live_get_console_address(xodk_ipv4_address address, xodk_live_console_address *console, xodk_live_session_id *session)
{
    return static_cast<xodk_live_result>(GetConsoleAddress(std::bit_cast<xodk::network::Ipv4Address>(address),
                                                           reinterpret_cast<ConsoleAddress *>(console), reinterpret_cast<SessionId *>(session)));
}

extern "C" const char *xodk_live_describe_connect_status(xodk_live_connect_status status)
{
    return DescribeConnectStatus(static_cast<ConnectStatus>(status));
}

extern "C" xodk_live_connect_status xodk_live_get_connect_status(xodk_ipv4_address address)
{
    return static_cast<xodk_live_connect_status>(GetConnectStatus(std::bit_cast<xodk::network::Ipv4Address>(address)));
}

extern "C" xodk_live_result xodk_live_connect_to_console(xodk_ipv4_address address)
{
    return static_cast<xodk_live_result>(ConnectToConsole(std::bit_cast<xodk::network::Ipv4Address>(address)));
}

extern "C" xodk_live_result xodk_live_release_secure_address(xodk_ipv4_address address)
{
    return static_cast<xodk_live_result>(ReleaseSecureAddress(std::bit_cast<xodk::network::Ipv4Address>(address)));
}

// --- Quality of service

extern "C" void xodk_live_listen_options_default(xodk_live_listen_options *options)
{
    ListenOptions defaults;
    *options = xodk_live_listen_options{};
    options->bits_per_second = defaults.bitsPerSecond;
    options->enabled = defaults.enabled;
}

extern "C" xodk_live_result xodk_live_start_listening(const xodk_live_session_id *session, const xodk_live_listen_options *options)
{
    ListenOptions converted;
    converted.data = std::span(static_cast<const std::byte *>(options->data), options->data_bytes);
    converted.bitsPerSecond = options->bits_per_second;
    converted.enabled = options->enabled;
    return static_cast<xodk_live_result>(StartListening(std::bit_cast<SessionId>(*session), converted));
}

extern "C" void xodk_live_stop_listening(const xodk_live_session_id *session)
{
    StopListening(std::bit_cast<SessionId>(*session));
}

extern "C" void xodk_live_quality_options_default(xodk_live_quality_options *options)
{
    QualityOptions defaults;
    options->probes = defaults.probes;
    options->bits_per_second = defaults.bitsPerSecond;
}

extern "C" xodk_live_result xodk_live_start_quality_lookup(const xodk_live_quality_target *targets, size_t target_count,
                                                           const xodk_live_quality_options *options, uint32_t *lookup)
{
    QualityOptions converted;
    converted.probes = options->probes;
    converted.bitsPerSecond = options->bits_per_second;
    return static_cast<xodk_live_result>(
        StartQualityLookup(std::span(reinterpret_cast<const QualityTarget *>(targets), target_count), converted, lookup));
}

extern "C" size_t xodk_live_get_quality_pending_count(uint32_t lookup)
{
    return GetQualityPendingCount(lookup);
}

extern "C" bool xodk_live_get_quality_info(uint32_t lookup, size_t target_index, xodk_live_quality_info *info)
{
    QualityInfo read;
    if (!GetQualityInfo(lookup, target_index, &read))
        return false;
    info->done = read.done;
    info->contacted = read.contacted;
    info->disabled = read.disabled;
    info->probes_sent = read.probesSent;
    info->probes_answered = read.probesAnswered;
    info->minimum_round_trip_milliseconds = read.minimumRoundTripMilliseconds;
    info->median_round_trip_milliseconds = read.medianRoundTripMilliseconds;
    info->upstream_bits_per_second = read.upstreamBitsPerSecond;
    info->downstream_bits_per_second = read.downstreamBitsPerSecond;
    info->data = read.data.data();
    info->data_bytes = read.data.size();
    return true;
}

extern "C" void xodk_live_release_quality_lookup(uint32_t lookup)
{
    ReleaseQualityLookup(lookup);
}

// --- The friends list

extern "C" xodk_live_result xodk_live_watch_friends(int port)
{
    return static_cast<xodk_live_result>(WatchFriends(port));
}

extern "C" void xodk_live_stop_watching_friends(int port)
{
    StopWatchingFriends(port);
}

extern "C" size_t xodk_live_get_friends(int port, xodk_live_friend *friends, size_t capacity)
{
    return GetFriends(port, std::span(reinterpret_cast<Friend *>(friends), capacity));
}

extern "C" xodk_live_result xodk_live_request_friend(int port, uint64_t user)
{
    return static_cast<xodk_live_result>(RequestFriend(port, user));
}

extern "C" xodk_live_result xodk_live_request_friend_by_gamertag(int port, const char *gamertag)
{
    return static_cast<xodk_live_result>(RequestFriendByGamertag(port, gamertag != nullptr ? std::string_view(gamertag) : std::string_view()));
}

extern "C" xodk_live_result xodk_live_get_gamertag_request_result(int port)
{
    return static_cast<xodk_live_result>(GetGamertagRequestResult(port));
}

extern "C" xodk_live_result xodk_live_answer_friend_request(int port, uint64_t user, xodk_live_request_answer answer)
{
    return static_cast<xodk_live_result>(AnswerFriendRequest(port, user, static_cast<RequestAnswer>(answer)));
}

extern "C" xodk_live_result xodk_live_remove_friend(int port, uint64_t user)
{
    return static_cast<xodk_live_result>(RemoveFriend(port, user));
}

extern "C" xodk_live_result xodk_live_get_friends_request_result(int port)
{
    return static_cast<xodk_live_result>(GetFriendsRequestResult(port));
}

// --- Invitations

extern "C" xodk_live_result xodk_live_invite_friends(int port, const xodk_live_session_id *session, const uint64_t *friends, size_t friend_count)
{
    return static_cast<xodk_live_result>(InviteFriends(port, std::bit_cast<SessionId>(*session), std::span(friends, friend_count)));
}

extern "C" xodk_live_result xodk_live_revoke_invites(int port, const xodk_live_session_id *session, const uint64_t *friends, size_t friend_count)
{
    return static_cast<xodk_live_result>(RevokeInvites(port, std::bit_cast<SessionId>(*session), std::span(friends, friend_count)));
}

extern "C" xodk_live_result xodk_live_answer_invite(int port, uint64_t inviter, xodk_live_invite_answer answer)
{
    return static_cast<xodk_live_result>(AnswerInvite(port, inviter, static_cast<InviteAnswer>(answer)));
}

extern "C" bool xodk_live_take_accepted_invite(xodk_live_accepted_invite *invite)
{
    return TakeAcceptedInvite(reinterpret_cast<AcceptedInvite *>(invite));
}

// --- Notifications

extern "C" uint32_t xodk_live_get_notifications(int port)
{
    return GetNotifications(port);
}

extern "C" void xodk_live_acknowledge_new_invite(int port)
{
    AcknowledgeNewInvite(port);
}

// --- Muted users

extern "C" size_t xodk_live_get_muted_users(int port, uint64_t *users, size_t capacity)
{
    return GetMutedUsers(port, std::span(users, capacity));
}

extern "C" xodk_live_result xodk_live_mute_user(int port, uint64_t user)
{
    return static_cast<xodk_live_result>(MuteUser(port, user));
}

extern "C" xodk_live_result xodk_live_unmute_user(int port, uint64_t user)
{
    return static_cast<xodk_live_result>(UnmuteUser(port, user));
}

// --- Writing and reading users' values

extern "C" xodk_live_result xodk_live_start_write_statistics(const xodk_live_statistic_entry *entries, size_t entry_count)
{
    StatisticEntries converted;
    return static_cast<xodk_live_result>(StartWriteStatistics(ConvertStatisticEntries(entries, entry_count, &converted)));
}

extern "C" size_t xodk_live_get_statistics_reply_bytes(const xodk_live_statistic_entry *entries, size_t entry_count)
{
    StatisticEntries converted;
    return GetStatisticsReplyBytes(ConvertStatisticEntries(entries, entry_count, &converted));
}

extern "C" xodk_live_result xodk_live_start_read_statistics(const xodk_live_statistic_entry *entries, size_t entry_count, void *reply_buffer,
                                                            size_t reply_buffer_bytes)
{
    StatisticEntries converted;
    return static_cast<xodk_live_result>(StartReadStatistics(ConvertStatisticEntries(entries, entry_count, &converted),
                                                             std::span(static_cast<std::byte *>(reply_buffer), reply_buffer_bytes)));
}

extern "C" bool xodk_live_get_read_statistic(size_t entry_index, size_t statistic_index, xodk_live_statistic *statistic)
{
    return GetReadStatistic(entry_index, statistic_index, reinterpret_cast<Statistic *>(statistic));
}

// --- A board's pages

extern "C" void xodk_live_leaderboard_options_default(xodk_live_leaderboard_options *options)
{
    LeaderboardOptions defaults;
    *options = xodk_live_leaderboard_options{};
    options->first_rank = defaults.firstRank;
    options->maximum_rows = defaults.maximumRows;
}

extern "C" size_t xodk_live_get_leaderboard_reply_bytes(size_t maximum_rows, size_t statistic_count)
{
    return GetLeaderboardReplyBytes(maximum_rows, statistic_count);
}

extern "C" xodk_live_result xodk_live_start_read_leaderboard(const xodk_live_leaderboard_options *options)
{
    LeaderboardOptions converted;
    converted.leaderboard = options->leaderboard;
    converted.firstRank = options->first_rank;
    converted.aroundUser = options->around_user;
    converted.maximumRows = options->maximum_rows;
    converted.statisticNumbers = std::span(options->statistic_numbers, options->statistic_count);
    converted.replyBuffer = std::span(static_cast<std::byte *>(options->reply_buffer), options->reply_buffer_bytes);
    return static_cast<xodk_live_result>(StartReadLeaderboard(converted));
}

extern "C" size_t xodk_live_get_leaderboard_row_count(void)
{
    return GetLeaderboardRowCount();
}

extern "C" uint32_t xodk_live_get_leaderboard_size(void)
{
    return GetLeaderboardSize();
}

extern "C" bool xodk_live_get_leaderboard_row(size_t index, xodk_live_leaderboard_row *row)
{
    return GetLeaderboardRow(index, reinterpret_cast<LeaderboardRow *>(row));
}

extern "C" bool xodk_live_get_leaderboard_statistic(size_t row_index, size_t statistic_index, xodk_live_statistic *statistic)
{
    return GetLeaderboardStatistic(row_index, statistic_index, reinterpret_cast<Statistic *>(statistic));
}

// --- Resetting

extern "C" xodk_live_result xodk_live_start_reset_statistics(uint64_t user, uint32_t leaderboard)
{
    return static_cast<xodk_live_result>(StartResetStatistics(user, leaderboard));
}

extern "C" xodk_live_result xodk_live_get_statistics_request_result(void)
{
    return static_cast<xodk_live_result>(GetStatisticsRequestResult());
}

// --- Profiles

namespace {

// A C text as the C++ API takes it: NULL is the empty text.
std::string_view ViewText(const char *text)
{
    return text != nullptr ? std::string_view(text) : std::string_view();
}

// A C pass code as the C++ API takes it.
std::optional<std::array<PasscodeInput, PASSCODE_INPUTS>> ConvertPasscode(bool hasPasscode, const uint8_t *inputs)
{
    if (!hasPasscode)
        return std::nullopt;
    std::array<PasscodeInput, PASSCODE_INPUTS> converted;
    std::memcpy(converted.data(), inputs, PASSCODE_INPUTS);
    return converted;
}

}  // namespace

extern "C" xodk_live_result xodk_live_start_create_profile(const xodk_live_new_profile *profile)
{
    NewProfile converted;
    converted.gamertag = ViewText(profile->gamertag);
    converted.passcode = ConvertPasscode(profile->has_passcode, profile->passcode);
    converted.voucher = ViewText(profile->voucher);
    converted.birthDate = profile->birth_date;
    converted.countryId = profile->country_id;
    converted.firstName = ViewText(profile->first_name);
    converted.lastName = ViewText(profile->last_name);
    converted.street1 = ViewText(profile->street1);
    converted.street2 = ViewText(profile->street2);
    converted.district = ViewText(profile->district);
    converted.city = ViewText(profile->city);
    converted.state = ViewText(profile->state);
    converted.postalCode = ViewText(profile->postal_code);
    converted.telephonePrefix = ViewText(profile->telephone_prefix);
    converted.telephoneNumber = ViewText(profile->telephone_number);
    converted.telephoneExtension = ViewText(profile->telephone_extension);
    converted.email = ViewText(profile->email);
    converted.cardHolder = ViewText(profile->card_holder);
    converted.cardNumber = ViewText(profile->card_number);
    converted.cardTypeId = profile->card_type_id;
    converted.cardExpiry = profile->card_expiry;
    converted.bankCode = ViewText(profile->bank_code);
    converted.branchCode = ViewText(profile->branch_code);
    converted.checkDigits = ViewText(profile->check_digits);
    converted.operatorOffers = profile->operator_offers;
    converted.partnerOffers = profile->partner_offers;
    return static_cast<xodk_live_result>(StartCreateProfile(converted));
}

extern "C" xodk_live_result xodk_live_start_recover_profile(const xodk_live_profile_recovery *recovery)
{
    ProfileRecovery converted;
    converted.gamertag = ViewText(recovery->gamertag);
    converted.passcode = ConvertPasscode(recovery->has_passcode, recovery->passcode);
    converted.telephonePrefix = ViewText(recovery->telephone_prefix);
    converted.telephoneNumber = ViewText(recovery->telephone_number);
    converted.telephoneExtension = ViewText(recovery->telephone_extension);
    converted.postalCode = ViewText(recovery->postal_code);
    converted.cardHolder = ViewText(recovery->card_holder);
    converted.cardNumber = ViewText(recovery->card_number);
    return static_cast<xodk_live_result>(StartRecoverProfile(converted));
}

extern "C" xodk_live_result xodk_live_start_check_gamertag(const char *gamertag, uint8_t country_id)
{
    return static_cast<xodk_live_result>(StartCheckGamertag(ViewText(gamertag), country_id));
}

extern "C" xodk_live_result xodk_live_get_profile_request_result(void)
{
    return static_cast<xodk_live_result>(GetProfileRequestResult());
}

extern "C" uint32_t xodk_live_get_profile_service_code(void)
{
    return GetProfileServiceCode();
}

extern "C" bool xodk_live_get_new_profile(xodk_live_stored_user *user)
{
    return GetNewProfile(reinterpret_cast<StoredUser *>(user));
}

extern "C" size_t xodk_live_get_gamertag_names(char (*names)[XODK_LIVE_GAMERTAG_NAME_BYTES], size_t capacity)
{
    return GetGamertagNames(std::span(reinterpret_cast<GamertagName *>(names), capacity));
}

extern "C" void xodk_live_cancel_profile_request(void)
{
    CancelProfileRequest();
}

// --- A service's registration interface

namespace {

RegistrationService ConvertService(const xodk_live_registration_service *service)
{
    RegistrationService converted;
    converted.host = ViewText(service->host);
    converted.port = service->port;
    converted.path = ViewText(service->path);
    converted.publicKey = std::span(static_cast<const std::byte *>(service->public_key), service->public_key != nullptr ? service->public_key_size : 0);
    return converted;
}

}  // namespace

static_assert(XODK_LIVE_MAX_REGISTRATION_TEXT_BYTES == MAX_REGISTRATION_TEXT_BYTES);

extern "C" xodk_live_result xodk_live_start_registration_request(const xodk_live_registration_service *service, const char *email)
{
    RegistrationRequest request;
    request.service = ConvertService(service);
    request.email = ViewText(email);
    return static_cast<xodk_live_result>(StartRegistrationRequest(request));
}

extern "C" xodk_live_result xodk_live_start_recovery_key_request(const xodk_live_registration_service *service, const char *gamertag)
{
    RecoveryKeyRequest request;
    request.service = ConvertService(service);
    request.gamertag = ViewText(gamertag);
    return static_cast<xodk_live_result>(StartRecoveryKeyRequest(request));
}

extern "C" xodk_live_result xodk_live_start_console_registration(const xodk_live_registration_service *service, const char *registration_key,
                                                                 const char *gamertag, const char *recovery_key)
{
    ConsoleRegistration registration;
    registration.service = ConvertService(service);
    registration.registrationKey = ViewText(registration_key);
    registration.gamertag = ViewText(gamertag);
    registration.recoveryKey = ViewText(recovery_key);
    return static_cast<xodk_live_result>(StartConsoleRegistration(registration));
}

extern "C" xodk_live_result xodk_live_get_registration_request_result(void)
{
    return static_cast<xodk_live_result>(GetRegistrationRequestResult());
}

extern "C" uint32_t xodk_live_get_registration_request_status(void)
{
    return GetRegistrationRequestStatus();
}

extern "C" const char *xodk_live_describe_registration_outcome(xodk_live_registration_outcome outcome)
{
    return DescribeRegistrationOutcome(static_cast<RegistrationOutcome>(outcome));
}

extern "C" xodk_live_registration_outcome xodk_live_get_registration_request_outcome(void)
{
    return static_cast<xodk_live_registration_outcome>(GetRegistrationRequestOutcome());
}

extern "C" uint32_t xodk_live_get_registration_retry_seconds(void)
{
    return GetRegistrationRetrySeconds();
}

extern "C" void xodk_live_cancel_registration_request(void)
{
    CancelRegistrationRequest();
}

static_assert(XODK_LIVE_REGISTRATION_OUTCOME_UNKNOWN == static_cast<int>(RegistrationOutcome::UNKNOWN));
static_assert(XODK_LIVE_REGISTRATION_OUTCOME_KEY_SENT == static_cast<int>(RegistrationOutcome::KEY_SENT));
static_assert(XODK_LIVE_REGISTRATION_OUTCOME_KEY_SENT_AGAIN == static_cast<int>(RegistrationOutcome::KEY_SENT_AGAIN));
static_assert(XODK_LIVE_REGISTRATION_OUTCOME_WAITING_FOR_APPROVAL == static_cast<int>(RegistrationOutcome::WAITING_FOR_APPROVAL));
static_assert(XODK_LIVE_REGISTRATION_OUTCOME_TOO_SOON == static_cast<int>(RegistrationOutcome::TOO_SOON));
static_assert(XODK_LIVE_MAX_REGISTRATION_RETRY_SECONDS == MAX_REGISTRATION_RETRY_SECONDS);

static_assert(XODK_LIVE_CONSOLE_ONLINE_KEY_UNREADABLE == static_cast<int>(ConsoleCredentials::ONLINE_KEY_UNREADABLE));
static_assert(offsetof(xodk_live_console_credentials_status, hard_disk_key_is_zero) == offsetof(ConsoleCredentialsStatus, hardDiskKeyIsZero));
static_assert(XODK_LIVE_CONSOLE_EEPROM_UNREADABLE == static_cast<int>(ConsoleCredentials::EEPROM_UNREADABLE));
static_assert(sizeof(xodk_live_console_credentials_status) == sizeof(ConsoleCredentialsStatus));
static_assert(offsetof(xodk_live_console_credentials_status, serial_number_has_non_digits) ==
              offsetof(ConsoleCredentialsStatus, serialNumberHasNonDigits));

extern "C" const char *xodk_live_describe_console_credentials(xodk_live_console_credentials credentials)
{
    return DescribeConsoleCredentials(static_cast<ConsoleCredentials>(credentials));
}

extern "C" void xodk_live_get_console_credentials_status(xodk_live_console_credentials_status *status)
{
    *std::bit_cast<ConsoleCredentialsStatus *>(status) = GetConsoleCredentialsStatus();
}

// --- Messages

extern "C" xodk_live_result xodk_live_watch_messages(int port)
{
    return static_cast<xodk_live_result>(WatchMessages(port));
}

extern "C" void xodk_live_stop_watching_messages(int port)
{
    StopWatchingMessages(port);
}

extern "C" size_t xodk_live_get_messages(int port, xodk_live_message *messages, size_t capacity)
{
    return GetMessages(port, std::span(reinterpret_cast<Message *>(messages), capacity));
}

extern "C" xodk_live_result xodk_live_get_inbox_result(int port)
{
    return static_cast<xodk_live_result>(GetInboxResult(port));
}

extern "C" xodk_live_result xodk_live_send_text_message(int port, const uint64_t *recipients, size_t recipient_count, const char *text)
{
    const std::string_view written = text != nullptr ? std::string_view(text) : std::string_view();
    return static_cast<xodk_live_result>(SendTextMessage(port, std::span(recipients, recipient_count), written));
}

extern "C" xodk_live_result xodk_live_get_message_send_result(int port, size_t index)
{
    return static_cast<xodk_live_result>(GetMessageSendResult(port, index));
}

extern "C" xodk_live_result xodk_live_start_read_message_text(int port, uint32_t message)
{
    return static_cast<xodk_live_result>(StartReadMessageText(port, message));
}

extern "C" bool xodk_live_get_message_text(int port, uint32_t message, char *text, size_t capacity)
{
    return GetMessageText(port, message, std::span(text, capacity));
}

extern "C" xodk_live_result xodk_live_mark_message_read(int port, uint32_t message)
{
    return static_cast<xodk_live_result>(MarkMessageRead(port, message));
}

extern "C" xodk_live_result xodk_live_delete_message(int port, uint32_t message)
{
    return static_cast<xodk_live_result>(DeleteMessage(port, message));
}

extern "C" xodk_live_result xodk_live_get_messages_request_result(int port)
{
    return static_cast<xodk_live_result>(GetMessagesRequestResult(port));
}
