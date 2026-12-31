// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title's side of a sign-in to an online service (<xodk/live/live.hpp>): one sign-in of the online area
// (online/logon/logon.h) with the requests that travel on it (online/services/services.h) and the presence service's
// client (online/presence/presence.h), stepped in that order by Update, and what a title is told about them: one state,
// one result, the users, the events. A sign-in is signed in once the presence service has taken its users and the
// console's NAT type is decided, as the service's own client library counts it, all inside the sign-in's 90 seconds.
// The sessions between consoles that run on the sign-in are in sessions.cpp, the users' friends in friends.cpp, the
// leaderboards in statistics.cpp and the profile requests in profiles.cpp; what the files share is in
// live/sign_in.h, which also says what the lock guards. Everything outside comes through live/services.h, so that
// this file runs on the build machine against a simulated service (tests/live_host).

#include <xodk/live/live.hpp>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <new>
#include <string_view>
#include "live/sign_in.h"

namespace xodk::live {

namespace keys = online::keys;
namespace logon = online::logon;
namespace presence = online::presence;
namespace services = online::services;
namespace sessions = online::sessions;
namespace ticket_cache = online::ticket_cache;

namespace {

// The sign-in; null before the first StartSignIn and after Shutdown.
SignIn *signIn = nullptr;

// What the title is told about the sign-in.
SignInState signInState = SignInState::SIGNED_OUT;
Result signInResult = Result::SUCCESS;
std::optional<logon::TitleNumbers> serviceTitle;  // SetServiceTitle's

// True once the users were named to the presence service in the sign-in under way.
bool isAliveStarted = false;

// The service's own code of the sign-in, or of the request on it, that failed last with SERVICE_FAILED; 0 from the
// start of each sign-in. A profile request's code is kept apart (profiles.cpp).
uint32_t lastServiceCode = 0;

// How the sign-in that failed last ended, for GetDiagnostics: the codes the sign-in itself forgets when it is signed
// out.
uint32_t endedServiceCode = 0;
uint32_t endedDetailCode = 0;
int32_t endedTicketServerError = 0;

// The presence client's counts of pulse replies when the sign-in under way started: it counts across sign-ins.
uint32_t pulseRepliesAtStart = 0;
uint32_t malformedPulseRepliesAtStart = 0;

// --- The log

// What is written, and the sign-in's step the last STEPS line named.
LogLevel logLevel = LogLevel::NONE;
logon::Phase loggedPhase = logon::Phase::IDLE;
uint32_t loggedClockCorrections = 0;
int64_t loggedClockCorrectionSeconds = 0;
bool loggedMachineAccountRecovery = false;
bool loggedMachineAccountRestored = false;
uint32_t loggedMachineCopiesTried = 0;

const char *DescribeSignInState(SignInState state)
{
    switch (state) {
    case SignInState::SIGNED_OUT:
        return "signed out";
    case SignInState::SIGNING_IN:
        return "signing in";
    case SignInState::SIGNED_IN:
        return "signed in";
    case SignInState::FAILED:
        return "failed";
    }
    return "unknown";
}

// --- Events

// The events the title has not taken yet, oldest first, in a ring.
std::array<Event, MAX_WAITING_EVENTS> waitingEvents{};
size_t firstWaitingEvent = 0;
size_t waitingEventCount = 0;
uint32_t droppedEventCount = 0;

const char *DescribeEventKind(EventKind kind)
{
    switch (kind) {
    case EventKind::SIGNED_IN:
        return "signed in";
    case EventKind::SIGN_IN_ENDED:
        return "sign-in ended";
    case EventKind::SESSION_REQUEST_DONE:
        return "session request done";
    case EventKind::SEARCH_DONE:
        return "search done";
    case EventKind::QUALITY_LOOKUP_DONE:
        return "quality lookup done";
    case EventKind::CONSOLE_CONNECTED:
        return "console connected";
    case EventKind::CONSOLE_LOST:
        return "console lost";
    case EventKind::FRIENDS_CHANGED:
        return "friends changed";
    case EventKind::INVITE_RECEIVED:
        return "invite received";
    case EventKind::FRIENDS_REQUEST_DONE:
        return "friends request done";
    case EventKind::STATISTICS_DONE:
        return "statistics done";
    case EventKind::HOSTED_SESSION_ADVERTISED:
        return "hosted session advertised";
    case EventKind::HOSTED_SESSION_LOST:
        return "hosted session lost";
    case EventKind::GAMERTAG_REQUEST_DONE:
        return "gamertag request done";
    case EventKind::PROFILE_REQUEST_DONE:
        return "profile request done";
    case EventKind::REGISTRATION_REQUEST_DONE:
        return "registration request done";
    case EventKind::CONSOLE_ACCOUNT_REQUEST_DONE:
        return "console account request done";
    case EventKind::MESSAGES_CHANGED:
        return "messages changed";
    case EventKind::MESSAGES_REQUEST_DONE:
        return "messages request done";
    }
    return "unknown";
}

// An event of a kind that names its result alone.
void PushResultEvent(EventKind kind, Result result)
{
    Event event{};
    event.kind = kind;
    event.result = result;
    PushEvent(event);
}

// --- The online area's results as a title gets them

// The codes of the service's own client library by which a service says why it refused a sign-in.
constexpr uint32_t CODE_CANNOT_ACCESS_SERVICE = 0x80151001;
constexpr uint32_t CODE_UPDATE_REQUIRED = 0x80151002;
constexpr uint32_t CODE_SERVERS_TOO_BUSY = 0x80151003;
constexpr uint32_t CODE_INVALID_USER = 0x80151006;

// The result of a sign-in whose users the presence service did not take.
Result ResultOfAlive(presence::Result result, uint32_t code)
{
    switch (result) {
    case presence::Result::SERVICE_UNAVAILABLE:
        return Result::SERVICE_NOT_GRANTED;
    case presence::Result::REQUEST_FAILED:
        return code == services::CODE_THROTTLED ? Result::THROTTLED : Result::SERVICE_UNREACHABLE;
    case presence::Result::SERVICE_FAILED:
        return ResultOfServiceCode(code);
    case presence::Result::TICKETS_REFUSED:
    case presence::Result::NOT_SIGNED_IN:
        return Result::CONNECTION_LOST;
    case presence::Result::IDLE:
    case presence::Result::RUNNING:
    case presence::Result::ALIVE:
    case presence::Result::NO_USERS:
    case presence::Result::REPLY_REFUSED:
        return Result::FAILED;
    }
    return Result::FAILED;
}

// The outcome of a key-exchange message as a title's diagnostics name it.
KeyExchangeOutcome OutcomeOfExchange(sessions::ExchangeOutcome outcome)
{
    switch (outcome) {
    case sessions::ExchangeOutcome::NONE:
        return KeyExchangeOutcome::NONE;
    case sessions::ExchangeOutcome::ACCEPTED:
        return KeyExchangeOutcome::ACCEPTED;
    case sessions::ExchangeOutcome::ANSWERED_AGAIN:
        return KeyExchangeOutcome::ANSWERED_AGAIN;
    case sessions::ExchangeOutcome::MALFORMED:
        return KeyExchangeOutcome::MALFORMED;
    case sessions::ExchangeOutcome::NOT_SIGNED_IN:
        return KeyExchangeOutcome::NOT_SIGNED_IN;
    case sessions::ExchangeOutcome::SESSION_NOT_REGISTERED:
        return KeyExchangeOutcome::SESSION_NOT_REGISTERED;
    case sessions::ExchangeOutcome::NO_ASSOCIATION:
        return KeyExchangeOutcome::NO_CONNECTION;
    case sessions::ExchangeOutcome::WRONG_STATE:
        return KeyExchangeOutcome::WRONG_STATE;
    case sessions::ExchangeOutcome::WRONG_NONCE:
        return KeyExchangeOutcome::WRONG_EXCHANGE;
    case sessions::ExchangeOutcome::INVALID_INDEX:
        return KeyExchangeOutcome::INVALID_SENDER;
    case sessions::ExchangeOutcome::WRONG_TAG:
        return KeyExchangeOutcome::WRONG_KEY;
    case sessions::ExchangeOutcome::OWN_ADDRESS_DIFFERS:
        return KeyExchangeOutcome::OWN_ADDRESS_DIFFERS;
    case sessions::ExchangeOutcome::SENDER_UNREACHABLE:
        return KeyExchangeOutcome::SENDER_UNREACHABLE;
    case sessions::ExchangeOutcome::OLD_MESSAGE_TIME:
        return KeyExchangeOutcome::OLD_MESSAGE;
    case sessions::ExchangeOutcome::IGNORED_AS_INITIATOR:
        return KeyExchangeOutcome::IGNORED;
    case sessions::ExchangeOutcome::NO_FREE_ASSOCIATION:
        return KeyExchangeOutcome::TABLE_FULL;
    case sessions::ExchangeOutcome::FAILED:
        return KeyExchangeOutcome::FAILED;
    }
    return KeyExchangeOutcome::FAILED;
}

// --- The stored accounts

// The pass code a stored account holds is four inputs, one a byte, the first input in the lowest byte.
bool IsPasscode(const keys::AccountRecord &account, std::span<const PasscodeInput, PASSCODE_INPUTS> inputs)
{
    uint32_t entered = 0;
    for (size_t index = 0; index < inputs.size(); index++)
        entered |= static_cast<uint32_t>(inputs[index]) << (8 * index);
    return entered == account.passcode;
}

// The accounts on the hard disk, as the sign-in of the running title reads them, in the order of the disk's slots;
// returns how many.
size_t LoadAccounts(std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> *accounts)
{
    keys::ConsoleAccess &console = GetConsoleAccess();
    keys::ConsoleIdentity identity = console.ReadIdentity();
    keys::TitleIdentity title = console.ReadTitleIdentity();
    return keys::LoadUserAccounts(console, title.environmentTag.data(), identity.hardDiskKey, *accounts);
}

// Puts the first count accounts in the order a console lists them in: by the time each last started a sign-in, the
// latest first. Each account in turn goes before the first one listed with an earlier time, so accounts with one time,
// and all that never signed in (time 0), keep the order of the disk's slots.
void OrderAccounts(std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> *accounts, size_t count)
{
    std::array<uint64_t, keys::USER_SLOT_COUNT> userIds{};
    std::array<uint64_t, keys::USER_SLOT_COUNT> times{};
    for (size_t index = 0; index < count; index++)
        userIds[index] = (*accounts)[index].userId;
    ticket_cache::LookUpLogonTimes(GetCacheStorage(), GetConsoleAccess().ReadIdentity().hardDiskKey, std::span(userIds).first(count),
                                   std::span(times).first(count));
    for (size_t index = 1; index < count; index++) {
        keys::AccountRecord account = (*accounts)[index];
        uint64_t time = times[index];
        size_t place = 0;
        while (place < index && times[place] >= time)
            place++;
        for (size_t moved = index; moved > place; moved--) {
            (*accounts)[moved] = (*accounts)[moved - 1];
            times[moved] = times[moved - 1];
        }
        (*accounts)[place] = account;
        times[place] = time;
    }
}

// --- A sign-in's request

// False for players that cannot be signed in together: nobody, a guest that names a user, itself, another guest or an
// empty port, or one user on two ports.
bool ArePlayersValid(const std::array<Player, PORT_COUNT> &players)
{
    bool anyUser = false;
    for (int port = 0; port < PORT_COUNT; port++) {
        const Player &player = players[static_cast<size_t>(port)];
        if (player.guestOfPort.has_value()) {
            int sponsorPort = *player.guestOfPort;
            if (player.user != 0 || sponsorPort < 0 || sponsorPort >= PORT_COUNT || sponsorPort == port)
                return false;
            const Player &sponsor = players[static_cast<size_t>(sponsorPort)];
            if (sponsor.user == 0 || sponsor.guestOfPort.has_value())
                return false;
            continue;
        }
        if (player.user == 0)
            continue;
        anyUser = true;
        for (int other = 0; other < port; other++) {
            if (players[static_cast<size_t>(other)].user == player.user)
                return false;
        }
    }
    return anyUser;
}

// Fills the request's users from the players and the accounts stored on the console. A guest is its user's account
// with a guest number, counted from 1 in the order of the ports. INVALID_ARGUMENT, NO_ACCOUNT, WRONG_PASSCODE.
Result PrepareUsers(const std::array<Player, PORT_COUNT> &players, logon::Request *request)
{
    if (!ArePlayersValid(players))
        return Result::INVALID_ARGUMENT;
    std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> accounts{};
    size_t accountCount = LoadAccounts(&accounts);
    for (size_t port = 0; port < players.size(); port++) {
        const Player &player = players[port];
        if (player.user == 0)
            continue;
        auto end = accounts.begin() + accountCount;
        auto account = std::find_if(accounts.begin(), end, [&player](const keys::AccountRecord &stored) {
            return stored.userId == player.user;
        });
        if (account == end)
            return Result::NO_ACCOUNT;
        if ((account->userOptions & keys::OPTION_PASSCODE_REQUIRED) != 0 && !IsPasscode(*account, player.passcode))
            return Result::WRONG_PASSCODE;
        request->users[port] = *account;
    }
    std::array<uint32_t, PORT_COUNT> guestCounts{};
    for (size_t port = 0; port < players.size(); port++) {
        if (!players[port].guestOfPort.has_value())
            continue;
        size_t sponsorPort = static_cast<size_t>(*players[port].guestOfPort);
        guestCounts[sponsorPort]++;
        request->users[port] = request->users[sponsorPort];
        request->users[port].userFlags = guestCounts[sponsorPort];
    }
    return Result::SUCCESS;
}

// --- The sign-in's course

// The bits of a signed-in user's flags that take a right away.
constexpr uint32_t USER_FLAG_VOICE_NOT_ALLOWED = 0x00010000;
constexpr uint32_t USER_FLAG_PURCHASE_NOT_ALLOWED = 0x00020000;

bool IsFailureCode(uint32_t code)
{
    return (code & 0x80000000) != 0;
}

// The service's own code for the user on a port: the one the sign-in's reply named, which a later one never replaces
// when it is a failure, else the one the presence service kept for the user, else 0.
uint32_t GetUserCode(size_t port)
{
    uint32_t signInCode = signIn->logon.GetUsers()[port].code;
    uint32_t presenceCode = signIn->users.GetUser(port).code;
    return IsFailureCode(signInCode) || presenceCode == 0 ? signInCode : presenceCode;
}

void SetSignInState(SignInState state, Result result)
{
    signInState = state;
    signInResult = result;
    Log(LogLevel::STATES, "%s, result \"%s\"", DescribeSignInState(state), DescribeResult(result));
}

// Ends the sign-in for a failure: the codes behind it are kept, the service is told when it still holds the console,
// and the sessions on the sign-in end with it.
void FailSignIn(Result result, logon::Milliseconds now)
{
    endedServiceCode = signIn->logon.GetServiceCode();
    endedDetailCode = signIn->logon.GetDetailCode();
    endedTicketServerError = signIn->logon.GetServerErrorCode();
    Log(LogLevel::STATES, "the sign-in ended: \"%s\" at step \"%s\", service code 0x%08X, detail code 0x%08X, ticket server error %d",
        logon::DescribeResult(signIn->logon.GetResult()), logon::DescribePhase(loggedPhase), static_cast<unsigned>(endedServiceCode),
        static_cast<unsigned>(endedDetailCode), static_cast<int>(endedTicketServerError));
    LogIgnoredErrors();
    if (signIn->logon.GetResult() == logon::Result::CLOCK_SKEW)
        LogClockFailure();
    signIn->users.Stop();
    signIn->logon.SignOut();
    SetSignInState(SignInState::FAILED, result);
    PushResultEvent(EventKind::SIGN_IN_ENDED, result);
    EndSessionsOfSignIn(now, false);
    EndFriendsOfSignIn();
    EndStatisticsOfSignIn();
    EndMessagesOfSignIn();
}

// The presence service took the users: each user is published as online, the title is signed in, and the sessions
// the console hosts are advertised at its new address. The service's own client library publishes no state by itself
// (the alive request carries none); Live sets the first one so that a title which never sets a state has its users
// seen as online.
void FinishSignIn()
{
    SetSignInState(SignInState::SIGNED_IN, Result::SUCCESS);
    for (size_t port = 0; port < logon::PORT_COUNT; port++) {
        if (HasOwnUser(port) && !signIn->users.SetUserState(port, presence::STATE_ONLINE, presence::SessionId{}, {}))
            Log(LogLevel::STATES, "the user on port %u could not be published as online", static_cast<unsigned>(port));
    }
    PushResultEvent(EventKind::SIGNED_IN, Result::SUCCESS);
    BeginSessionsOfSignIn();
    BeginFriendsOfSignIn();
}

// One step of a sign-in under way, after the sign-in and the presence client have taken theirs. established is the
// sign-in's result of this frame, from before the presence client's step.
void StepSignIn(logon::Result established, logon::Milliseconds now)
{
    if (established == logon::Result::RUNNING)
        return;
    if (established != logon::Result::ESTABLISHED) {
        FailSignIn(ResultOfSignIn(established, signIn->logon.GetServiceCode()), now);
        return;
    }
    if (!isAliveStarted) {
        // A sign-in that was granted neither the presence service nor the signature service is established without
        // a connection to a gateway: nothing can be asked of the service.
        if (!signIn->logon.HasAssociation()) {
            FailSignIn(Result::SERVICE_NOT_GRANTED, now);
            return;
        }
        isAliveStarted = true;
        presence::Result started = signIn->users.Start(now);
        Log(LogLevel::STEPS, "the users are named to the presence service: \"%s\"", presence::DescribeResult(started));
    }
    presence::Result alive = signIn->users.GetResult();
    if (alive != presence::Result::ALIVE && alive != presence::Result::RUNNING) {
        FailSignIn(ResultOfAlive(alive, signIn->users.GetCode()), now);
        return;
    }
    // The title is signed in once the console's NAT type is decided as well, so that the type it reads then is the
    // one it can act on.
    if (alive == presence::Result::ALIVE && !signIn->logon.IsDecidingNATType()) {
        FinishSignIn();
        return;
    }
    // The sign-in's 90 seconds hold for the presence service's answer and the NAT type's decision too.
    if (now >= signIn->logon.GetOverallDeadline())
        FailSignIn(Result::SERVICE_UNREACHABLE, now);
}

// The sign-in's slow work (the hard disk, a key exchange's arithmetic; online/logon/logon.h) runs here without the
// lock, so that the network's thread waits for the lock no longer than a step itself takes; what the work found is
// applied under the lock, where the sign-in goes on to its next wait. hasWork says that work was taken under the lock
// already.
void RunSlowWork(bool hasWork)
{
    while (hasWork) {
        signIn->logon.RunSlowWork();
        ServiceLock lock;
        signIn->logon.FinishSlowWork(GetFrameTime());
        hasWork = signIn->logon.BeginSlowWork();
    }
}

// A STEPS line when the sign-in has moved to another step.
void LogStep()
{
    logon::Phase phase = signIn->logon.GetPhase();
    if (phase == loggedPhase)
        return;
    loggedPhase = phase;
    Log(LogLevel::STEPS, "step \"%s\", %u datagrams to the ticket servers, %u to the gateway", logon::DescribePhase(phase),
        static_cast<unsigned>(signIn->logon.GetKerberosDatagramCount()), static_cast<unsigned>(signIn->logon.GetGatewayDatagramCount()));
}

}  // namespace

// --- What the live area's files share (live/sign_in.h)

SignIn::SignIn(const logon::Interfaces &interfaces)
    : logon(interfaces), transport(&logon, interfaces.environment), users(&logon, &transport, interfaces.environment),
      host(&logon, &transport, hostRequest), search(&logon, &transport, searchRequest),
      peers({&logon, interfaces.transport, interfaces.environment}), quality(&peers, {&logon, interfaces.transport, interfaces.environment}),
      boards(&logon, &transport, statisticsRequest), environment(interfaces.environment)
{}

SignIn *GetSignIn()
{
    return signIn;
}

bool IsSignedIn()
{
    return signInState == SignInState::SIGNED_IN;
}

Result OpenSignIn()
{
    logon::Interfaces interfaces;
    Result opened = OpenServices(&interfaces);
    if (opened != Result::SUCCESS)
        return opened;
    if (signIn != nullptr)
        return Result::SUCCESS;
    signIn = new (std::nothrow) SignIn(interfaces);
    if (signIn == nullptr)
        return Result::OUT_OF_MEMORY;
    signIn->logon.DeferSlowWork(true);
    Result stacked = StartSessionStack(&signIn->logon, &signIn->peers, &signIn->quality);
    if (stacked != Result::SUCCESS) {
        delete signIn;
        signIn = nullptr;
        CloseServices();
        return stacked;
    }
    return Result::SUCCESS;
}

// A user the service flagged with a failure code is signed in like any other.
bool HasOwnUser(size_t port)
{
    if (signInState != SignInState::SIGNED_IN || port >= logon::PORT_COUNT)
        return false;
    const logon::UserInfo &user = signIn->logon.GetUsers()[port];
    return user.userId != 0 && (user.userFlags & logon::USER_FLAG_GUEST_MASK) == 0;
}

ServiceLock::ServiceLock()
{
    LockServices();
}

ServiceLock::~ServiceLock()
{
    UnlockServices();
}

Result ResultOfServiceCode(uint32_t code)
{
    switch (code) {
    case CODE_CANNOT_ACCESS_SERVICE:
        return Result::SERVICE_UNREACHABLE;
    case CODE_UPDATE_REQUIRED:
        return Result::UPDATE_REQUIRED;
    case CODE_SERVERS_TOO_BUSY:
    case logon::CODE_PRESENCE_SERVER_BUSY:
        return Result::SERVERS_BUSY;
    case CODE_INVALID_USER:
        return Result::USER_REFUSED;
    default:
        lastServiceCode = code;
        return Result::SERVICE_FAILED;
    }
}

// Every cause the service's own client library reports as "cannot
// access service" (a name without an address, a server that does not answer or refuses the console, a key exchange
// that fails, the 90 seconds) is SERVICE_UNREACHABLE.
Result ResultOfSignIn(logon::Result result, uint32_t serviceCode)
{
    switch (result) {
    case logon::Result::RUNNING:
        return Result::RUNNING;
    case logon::Result::ESTABLISHED:
    case logon::Result::SIGNED_OUT:
        return Result::SUCCESS;
    case logon::Result::INVALID_REQUEST:
    case logon::Result::NO_GUEST_ACCESS:
        return Result::INVALID_ARGUMENT;
    case logon::Result::NO_NETWORK:
        return Result::NO_NETWORK;
    case logon::Result::INVALID_USER:
        return Result::USER_REFUSED;
    case logon::Result::REQUEST_TOO_LARGE:
        return Result::TOO_LARGE;
    case logon::Result::OUT_OF_MEMORY:
        return Result::OUT_OF_MEMORY;
    case logon::Result::CONNECTION_LOST:
        return Result::CONNECTION_LOST;
    case logon::Result::DUPLICATE_LOGON:
        return Result::SIGNED_IN_ELSEWHERE;
    case logon::Result::SERVERS_TOO_BUSY:
        return Result::SERVERS_BUSY;
    case logon::Result::STORAGE_FAILED:
        return Result::FAILED;
    case logon::Result::PRESENCE_FAILED:
        // The presence client's own result says more and is what ends such a sign-in (ResultOfAlive).
        return Result::FAILED;
    case logon::Result::SERVICE_REFUSED:
        return ResultOfServiceCode(serviceCode);
    case logon::Result::MACHINE_UNKNOWN:
    case logon::Result::MACHINE_ACCOUNT_UNUSABLE:
        return Result::CONSOLE_NOT_REGISTERED;
    case logon::Result::MACHINE_REFUSED:
        return Result::NO_CONSOLE_CREDENTIALS;
    case logon::Result::MACHINE_ACCOUNT_PROVEN:
        return Result::SUCCESS;
    case logon::Result::CLOCK_SKEW:
        return Result::CLOCK_SKEW;
    case logon::Result::NAME_LOOKUP_TIMED_OUT:
    case logon::Result::NAME_LOOKUP_FAILED:
    case logon::Result::MACHINE_ACCOUNT_FAILED:
    case logon::Result::MACHINE_ACCOUNT_TIMED_OUT:
    case logon::Result::AUTHENTICATION_FAILED:
    case logon::Result::AUTHENTICATION_TIMED_OUT:
    case logon::Result::SERVICE_TICKET_FAILED:
    case logon::Result::SERVICE_TICKET_TIMED_OUT:
    case logon::Result::GATEWAY_UNREACHABLE:
    case logon::Result::INTEGRITY_CHALLENGE:
    case logon::Result::TIMED_OUT:
        return Result::SERVICE_UNREACHABLE;
    }
    return Result::FAILED;
}

Result ResultOfCall(services::CallResult ended)
{
    switch (ended) {
    case services::CallResult::TIMED_OUT:
        return Result::TIMED_OUT;
    case services::CallResult::SERVICE_UNAVAILABLE:
        return Result::SERVICE_NOT_GRANTED;
    case services::CallResult::LINK_DOWN:
        return Result::CONNECTION_LOST;
    case services::CallResult::CONNECTION_REFUSED:
    case services::CallResult::CONNECTION_RESET:
    case services::CallResult::CONNECTION_CLOSED:
    case services::CallResult::CONNECTION_TIMED_OUT:
        return Result::SERVICE_UNREACHABLE;
    default:
        break;
    }
    return Result::FAILED;
}

void PushEvent(const Event &event)
{
    if (waitingEventCount == waitingEvents.size()) {
        firstWaitingEvent = (firstWaitingEvent + 1) % waitingEvents.size();
        waitingEventCount--;
        droppedEventCount++;
    }
    waitingEvents[(firstWaitingEvent + waitingEventCount) % waitingEvents.size()] = event;
    waitingEventCount++;
    Log(LogLevel::STEPS, "event \"%s\", result \"%s\"", DescribeEventKind(event.kind), DescribeResult(event.result));
}

void Log(LogLevel level, const char *format, ...)
{
    if (static_cast<uint8_t>(logLevel) < static_cast<uint8_t>(level))
        return;
    char line[192];
    int prefix = std::snprintf(line, sizeof(line), "live: ");
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line + prefix, sizeof(line) - static_cast<size_t>(prefix), format, arguments);
    va_end(arguments);
    WriteLogLine(line);
}

void LogIgnoredErrors()
{
    uint32_t unreadable = signIn->logon.GetUnreadableErrorCount();
    if (unreadable > 0)
        Log(LogLevel::STATES, "%u error messages of the ticket servers could not be read", static_cast<unsigned>(unreadable));
    uint32_t count = signIn->logon.GetIgnoredErrorCount();
    if (count == 0)
        return;
    // The error's text and the request's nonce travel in the clear: the two side by side show why they did not match.
    std::span<const std::byte> text = signIn->logon.GetIgnoredErrorText();
    char textHex[2 * 8 + 1] = "";
    for (size_t index = 0; index < text.size(); index++)
        std::snprintf(textHex + 2 * index, 3, "%02x", static_cast<unsigned>(text[index]));
    Log(LogLevel::STATES,
        "%u errors of the ticket servers were not acted on, the last with code %d and the text %s (%u bytes); the last request's nonce is 0x%08X",
        static_cast<unsigned>(count), static_cast<int>(signIn->logon.GetIgnoredErrorCode()), textHex, static_cast<unsigned>(text.size()),
        static_cast<unsigned>(signIn->logon.GetLastRequestNonce()));
}

// A STATES line for each time a sign-in set the console's system clock. A sign-in that starts counts from zero again.
void LogClockCorrection()
{
    uint32_t count = signIn->logon.GetClockCorrectionCount();
    if (count < loggedClockCorrections) {
        loggedClockCorrections = 0;
        loggedClockCorrectionSeconds = 0;
    }
    if (count == loggedClockCorrections)
        return;
    int64_t seconds = signIn->logon.GetClockCorrectionSeconds();
    Log(LogLevel::STATES, "console clock was %+lld s off; set from the service", static_cast<long long>(seconds - loggedClockCorrectionSeconds));
    loggedClockCorrections = count;
    loggedClockCorrectionSeconds = seconds;
}

// A STATES line when a sign-in turns to a new machine account because the stored one got no answer.
void LogMachineAccountRecovery()
{
    bool tried = signIn->logon.WasMachineAccountRecoveryTried();
    if (tried && !loggedMachineAccountRecovery) {
        Log(LogLevel::STATES, "the service is there and gave the machine account (%.*s) no reply to accept: %u replies not understood",
            static_cast<int>(signIn->logon.GetStoredMachineDomain().size()), signIn->logon.GetStoredMachineDomain().data(),
            static_cast<unsigned>(signIn->logon.GetUnusableReplyCount()));
    }
    loggedMachineAccountRecovery = tried;
    bool restored = signIn->logon.WasMachineAccountRestored();
    if (restored && !loggedMachineAccountRestored) {
        Log(LogLevel::STATES, "the machine account kept for the users' domain was written back into the console's store (%.*s)",
            static_cast<int>(signIn->logon.GetStoredMachineDomain().size()), signIn->logon.GetStoredMachineDomain().data());
    }
    loggedMachineAccountRestored = restored;
    uint32_t copies = signIn->logon.GetMachineCopiesTried();
    if (copies > loggedMachineCopiesTried)
        Log(LogLevel::STATES, "trying a kept machine account without a service, number %u", static_cast<unsigned>(copies));
    loggedMachineCopiesTried = copies;
}

// A sign-in that ended because the service refuses the console's time says so whatever the level set: the console's
// date and time need setting by hand.
void LogClockFailure()
{
    char line[160];
    std::snprintf(line, sizeof(line),
                  "live: the service refuses the console's date and time; %u clock-skew answers, clock set %u times (%+lld s), service time %s",
                  static_cast<unsigned>(signIn->logon.GetClockSkewErrorCount()), static_cast<unsigned>(signIn->logon.GetClockCorrectionCount()),
                  static_cast<long long>(signIn->logon.GetClockCorrectionSeconds()), signIn->logon.WasServerTimeRefused() ? "not usable" : "applied");
    WriteLogLine(line);
}

// --- Results

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::RUNNING:
        return "under way";
    case Result::BUSY:
        return "a request of this kind runs already";
    case Result::INVALID_ARGUMENT:
        return "invalid argument";
    case Result::NOT_SIGNED_IN:
        return "not signed in";
    case Result::GUEST_NOT_ALLOWED:
        return "not allowed for a guest";
    case Result::NO_NETWORK:
        return "no network connection";
    case Result::NO_ACCOUNT:
        return "the account is not on this console";
    case Result::WRONG_PASSCODE:
        return "wrong pass code";
    case Result::SERVICE_UNREACHABLE:
        return "the service cannot be reached";
    case Result::SERVERS_BUSY:
        return "the servers are busy";
    case Result::UPDATE_REQUIRED:
        return "an update of the title is required";
    case Result::USER_REFUSED:
        return "the service refused the account";
    case Result::CONNECTION_LOST:
        return "the connection was lost";
    case Result::SIGNED_IN_ELSEWHERE:
        return "the account signed in on another console";
    case Result::SERVICE_NOT_GRANTED:
        return "the service is not available to this sign-in";
    case Result::SERVICE_FAILED:
        return "the service failed";
    case Result::THROTTLED:
        return "the service asked to wait";
    case Result::TIMED_OUT:
        return "timed out";
    case Result::TOO_LARGE:
        return "too large";
    case Result::NOT_REGISTERED:
        return "the session's key is not registered";
    case Result::ALREADY_REGISTERED:
        return "already registered";
    case Result::TABLE_FULL:
        return "the table is full";
    case Result::OUT_OF_MEMORY:
        return "out of memory";
    case Result::FAILED:
        return "failed";
    case Result::NOT_IN_LIST:
        return "the user is not in the friends list";
    case Result::ALREADY_IN_LIST:
        return "the user is a friend already";
    case Result::NO_FREE_SLOT:
        return "no account slot is free on this console";
    case Result::STORAGE_FAILED:
        return "the account was not stored on this console";
    case Result::CANCELLED:
        return "cancelled";
    case Result::INVALID_REPLY:
        return "the service's reply was not understood";
    case Result::CONSOLE_NOT_REGISTERED:
        return "the service does not know this console or refused its keys";
    case Result::CONSOLE_KEYS_REFUSED:
        return "the service knows this console with other keys";
    case Result::KEY_REFUSED:
        return "the service refused the key";
    case Result::FIELD_REFUSED:
        return "the service refused a field of the request";
    case Result::NO_CONSOLE_CREDENTIALS:
        return "this console has no serial number and online key of its own";
    case Result::CLOCK_SKEW:
        return "the service refuses the console's date and time";
    }
    return "unknown";
}

uint32_t GetServiceCode()
{
    return lastServiceCode;
}

// --- Users

size_t GetStoredUsers(std::span<StoredUser> users)
{
    std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> accounts{};
    size_t stored = LoadAccounts(&accounts);
    OrderAccounts(&accounts, stored);
    size_t count = std::min(stored, users.size());
    static_assert(GAMERTAG_BYTES == keys::GAMERTAG_BYTES && MAX_STORED_USERS == keys::USER_SLOT_COUNT);
    for (size_t index = 0; index < count; index++) {
        users[index].id = accounts[index].userId;
        users[index].gamertag = accounts[index].gamertag;
        users[index].requiresPasscode = (accounts[index].userOptions & keys::OPTION_PASSCODE_REQUIRED) != 0;
    }
    return count;
}

bool CheckPasscode(UserId user, std::span<const PasscodeInput, PASSCODE_INPUTS> inputs)
{
    std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> accounts{};
    size_t count = LoadAccounts(&accounts);
    for (size_t index = 0; index < count; index++) {
        if (accounts[index].userId == user)
            return (accounts[index].userOptions & keys::OPTION_PASSCODE_REQUIRED) == 0 || IsPasscode(accounts[index], inputs);
    }
    return false;
}

Result GetStoredUserDetails(UserId user, StoredUserDetails *details)
{
    *details = StoredUserDetails{};
    keys::ConsoleAccess &console = GetConsoleAccess();
    keys::ConsoleIdentity identity = console.ReadIdentity();
    keys::AccountRecord account;
    std::optional<uint32_t> slot = keys::FindUserAccount(console, console.ReadTitleIdentity().environmentTag.data(), identity.hardDiskKey, user, &account);
    if (!slot.has_value())
        return Result::NO_ACCOUNT;
    static_assert(DOMAIN_BYTES == keys::DOMAIN_BYTES && REALM_BYTES == keys::REALM_BYTES);
    details->id = account.userId;
    details->gamertag = account.gamertag;
    details->requiresPasscode = (account.userOptions & keys::OPTION_PASSCODE_REQUIRED) != 0;
    details->domain = account.domain;
    details->realm = account.realm;
    details->slot = static_cast<uint8_t>(*slot);
    ticket_cache::LookUpLogonTimes(GetCacheStorage(), identity.hardDiskKey, std::span(&account.userId, 1), std::span(&details->lastSignInTime, 1));
    return Result::SUCCESS;
}

Result GetConsoleAccount(ConsoleAccount *account)
{
    *account = ConsoleAccount{};
    keys::ConsoleAccess &console = GetConsoleAccess();
    keys::ConsoleIdentity identity = console.ReadIdentity();
    keys::AccountRecord machine;
    keys::Result loaded = keys::LoadMachineAccount(console, console.ReadTitleIdentity().environmentTag.data(), identity.hardDiskKey, &machine);
    if (loaded == keys::Result::SUCCESS) {
        static_assert(sizeof(account->name) == sizeof(machine.gamertag) && sizeof(account->domain) == sizeof(machine.domain));
        account->name = machine.gamertag;
        account->domain = machine.domain;
    }
    machine = keys::AccountRecord{};
    if (loaded == keys::Result::SUCCESS)
        return Result::SUCCESS;
    return loaded == keys::Result::READ_FAILED ? Result::FAILED : Result::NO_ACCOUNT;
}

Result UseConsoleAccount(std::string_view domain)
{
    if (domain.empty() || domain.size() >= DOMAIN_BYTES)
        return Result::INVALID_ARGUMENT;
    if (signInState == SignInState::SIGNING_IN || IsProfileRequestRunning())
        return Result::BUSY;
    keys::ConsoleAccess &console = GetConsoleAccess();
    keys::ConsoleIdentity identity = console.ReadIdentity();
    keys::TitleIdentity title = console.ReadTitleIdentity();
    keys::AccountRecord stored;
    keys::Result loaded = keys::LoadMachineAccount(console, title.environmentTag.data(), identity.hardDiskKey, &stored);
    if (loaded == keys::Result::READ_FAILED)
        return Result::FAILED;
    bool hasStored = loaded == keys::Result::SUCCESS;
    if (hasStored && ticket_cache::IsSameDomain(std::string_view(stored.domain.data(), strnlen(stored.domain.data(), stored.domain.size())), domain))
        return Result::SUCCESS;
    stored = keys::AccountRecord{};
    keys::AccountRecord kept;
    if (!ticket_cache::FindServiceMachineAccount(GetCacheStorage(), identity.hardDiskKey, domain, &kept))
        return Result::NO_ACCOUNT;
    keys::Result replaced = logon::ReplaceStoredMachineAccount(console, GetCacheStorage(), title.environmentTag.data(), identity.hardDiskKey, kept);
    kept = keys::AccountRecord{};
    if (replaced != keys::Result::SUCCESS)
        return Result::FAILED;
    Log(LogLevel::STATES, "the console's machine account is now the one kept for %.*s", static_cast<int>(domain.size()), domain.data());
    return Result::SUCCESS;
}

Result StoreConsoleAccount(const NewConsoleAccount &account)
{
    bool textsFit = !account.name.empty() && account.name.size() < GAMERTAG_BYTES && !account.domain.empty() && account.domain.size() < DOMAIN_BYTES &&
                    !account.realm.empty() && account.realm.size() < REALM_BYTES;
    if (account.id == 0 || account.key == std::array<std::byte, 16>{} || !textsFit)
        return Result::INVALID_ARGUMENT;
    if (signInState == SignInState::SIGNING_IN || IsProfileRequestRunning())
        return Result::BUSY;
    keys::ConsoleAccess &console = GetConsoleAccess();
    keys::ConsoleIdentity identity = console.ReadIdentity();
    keys::AccountRecord record;
    record.userId = account.id;
    std::copy(account.name.begin(), account.name.end(), record.gamertag.begin());
    std::copy(account.domain.begin(), account.domain.end(), record.domain.begin());
    std::copy(account.realm.begin(), account.realm.end(), record.realm.begin());
    static_assert(sizeof(record.key) == sizeof(account.key));
    std::memcpy(record.key.data(), account.key.data(), record.key.size());
    keys::Result replaced =
        logon::ReplaceStoredMachineAccount(console, GetCacheStorage(), console.ReadTitleIdentity().environmentTag.data(), identity.hardDiskKey, record);
    record = keys::AccountRecord{};
    if (replaced != keys::Result::SUCCESS)
        return replaced == keys::Result::INVALID_FIELD ? Result::INVALID_ARGUMENT : Result::FAILED;
    Log(LogLevel::STATES, "a machine account for %.*s was written into the console's store", static_cast<int>(account.domain.size()),
        account.domain.data());
    return Result::SUCCESS;
}

bool HasConsoleAccount(std::string_view domain)
{
    if (domain.empty() || domain.size() >= DOMAIN_BYTES)
        return false;
    ConsoleAccount stored;
    if (GetConsoleAccount(&stored) == Result::SUCCESS && ticket_cache::IsSameDomain(stored.domain.data(), domain))
        return true;
    keys::AccountRecord kept;
    return ticket_cache::FindServiceMachineAccount(GetCacheStorage(), GetConsoleAccess().ReadIdentity().hardDiskKey, domain, &kept);
}

Result DeleteConsoleAccount(std::string_view domain)
{
    if (domain.empty() || domain.size() >= DOMAIN_BYTES)
        return Result::INVALID_ARGUMENT;
    if (signInState == SignInState::SIGNING_IN || signInState == SignInState::SIGNED_IN || IsProfileRequestRunning())
        return Result::BUSY;
    ConsoleAccount stored;
    Result read = GetConsoleAccount(&stored);
    if (read == Result::FAILED)
        return Result::FAILED;
    keys::ConsoleAccess &console = GetConsoleAccess();
    const keys::ConsoleKey hardDiskKey = console.ReadIdentity().hardDiskKey;
    // The copies first: one that stayed would be put back into the store by the next switch to the service.
    bool hadCopies = false;
    if (!ticket_cache::DeleteServiceMachineAccounts(GetCacheStorage(), hardDiskKey, domain, &hadCopies))
        return Result::FAILED;
    bool isStored = read == Result::SUCCESS && ticket_cache::IsSameDomain(stored.domain.data(), domain);
    if (isStored && keys::DeleteMachineAccount(console, console.ReadTitleIdentity().environmentTag.data()) != keys::Result::SUCCESS)
        return Result::FAILED;
    if (!isStored && !hadCopies)
        return Result::NO_ACCOUNT;
    ticket_cache::ClearResult tickets = ticket_cache::ClearTickets(GetCacheStorage(), hardDiskKey);
    if (tickets != ticket_cache::ClearResult::SUCCESS)
        Log(LogLevel::STATES, "the kept sign-in tickets were not cleared: \"%s\"", ticket_cache::DescribeClearResult(tickets));
    Log(LogLevel::STATES, "the console's machine account for %.*s was deleted", static_cast<int>(domain.size()), domain.data());
    return Result::SUCCESS;
}

Result DeleteStoredUser(UserId user)
{
    if (signInState == SignInState::SIGNING_IN || signInState == SignInState::SIGNED_IN || IsProfileRequestRunning())
        return Result::BUSY;
    keys::ConsoleAccess &console = GetConsoleAccess();
    keys::ConsoleIdentity identity = console.ReadIdentity();
    keys::Result deleted = keys::DeleteUserAccount(console, console.ReadTitleIdentity().environmentTag.data(), identity.hardDiskKey, user);
    if (deleted == keys::Result::NO_ACCOUNT)
        return Result::NO_ACCOUNT;
    if (deleted != keys::Result::SUCCESS) {
        Log(LogLevel::STATES, "the stored user was not deleted: \"%s\"", keys::DescribeResult(deleted));
        return Result::FAILED;
    }
    // The account is gone: what the kept files still hold of it is no reason to fail, and is logged.
    ticket_cache::ClearResult entries = ticket_cache::DeleteUserEntries(GetCacheStorage(), identity.hardDiskKey, user);
    if (entries != ticket_cache::ClearResult::SUCCESS)
        Log(LogLevel::STATES, "the deleted user's kept lists were not cleared: \"%s\"", ticket_cache::DescribeClearResult(entries));
    ticket_cache::ClearResult tickets = ticket_cache::ClearTickets(GetCacheStorage(), identity.hardDiskKey);
    if (tickets != ticket_cache::ClearResult::SUCCESS)
        Log(LogLevel::STATES, "the kept sign-in tickets were not cleared: \"%s\"", ticket_cache::DescribeClearResult(tickets));
    return Result::SUCCESS;
}

// --- The kept tickets

Result ClearKeptTickets()
{
    if (signInState == SignInState::SIGNING_IN || IsProfileRequestRunning())
        return Result::BUSY;
    switch (ticket_cache::ClearTickets(GetCacheStorage(), GetConsoleAccess().ReadIdentity().hardDiskKey)) {
    case ticket_cache::ClearResult::SUCCESS:
        return Result::SUCCESS;
    case ticket_cache::ClearResult::OUT_OF_MEMORY:
        return Result::OUT_OF_MEMORY;
    case ticket_cache::ClearResult::NOT_A_CACHE:
    case ticket_cache::ClearResult::WRITE_FAILED:
        break;
    }
    return Result::FAILED;
}

Result ClearKeptMachineAccounts()
{
    if (signInState == SignInState::SIGNING_IN || IsProfileRequestRunning())
        return Result::BUSY;
    return ticket_cache::ClearMachineAccounts(GetCacheStorage()) ? Result::SUCCESS : Result::FAILED;
}

// --- Signing in

void SetServiceTitle(const std::optional<ServiceTitle> &title)
{
    serviceTitle.reset();
    if (title.has_value())
        serviceTitle = logon::TitleNumbers{title->id, title->version, title->regions};
}

const std::optional<logon::TitleNumbers> &GetServiceTitle()
{
    return serviceTitle;
}

Result StartSignIn(const SignInOptions &options)
{
    static_assert(PORT_COUNT == logon::PORT_COUNT);
    logon::Request request;
    Result prepared = PrepareUsers(options.players, &request);
    if (prepared != Result::SUCCESS)
        return prepared;
    if (IsProfileRequestRunning())
        return Result::BUSY;
    SignOut();
    Result opened = OpenSignIn();
    if (opened != Result::SUCCESS)
        return opened;

    // Presence, messages and what they need come with any user.
    std::array<uint32_t, 2> serviceIds{};
    size_t serviceCount = 0;
    if (options.matchmaking)
        serviceIds[serviceCount++] = logon::SERVICE_MATCHMAKING;
    if (options.statistics)
        serviceIds[serviceCount++] = logon::SERVICE_STATISTICS;
    request.serviceIds = std::span(serviceIds).first(serviceCount);
    request.title = serviceTitle;
    // The lists the hard disk holds for the users, whose versions the presence client names to the service.
    std::array<UserId, PORT_COUNT> listUsers{};
    for (size_t port = 0; port < listUsers.size(); port++)
        listUsers[port] = options.players[port].user;
    LoadListsForSignIn(listUsers);
    ServiceLock lock;
    logon::Result started = signIn->logon.Start(request, GetFrameTime());
    if (started != logon::Result::RUNNING) {
        Result refused = ResultOfSignIn(started, signIn->logon.GetServiceCode());
        signIn->logon.SignOut();
        return refused;
    }
    isAliveStarted = false;
    // A code is of the sign-in it came up in: one from before this sign-in, a failed sign-in's or a request's, is gone.
    lastServiceCode = 0;
    ResetLockTimes();
    pulseRepliesAtStart = signIn->users.GetPulseReplyCount();
    malformedPulseRepliesAtStart = signIn->users.GetMalformedPulseReplyCount();
    endedServiceCode = 0;
    endedDetailCode = 0;
    endedTicketServerError = 0;
    loggedPhase = logon::Phase::IDLE;
    SetSignInState(SignInState::SIGNING_IN, Result::RUNNING);
    return Result::SUCCESS;
}

// The step itself runs under the lock and neither reads the disk nor computes a key: what it leaves as slow work,
// the users' lists that are to be written among it, runs after it, with the lock released.
SignInState Update()
{
    StepRegistration();
    if (signIn == nullptr)
        return signInState;
    bool hasSlowWork = false;
    {
        ServiceLock lock;
        logon::Milliseconds now = GetFrameTime();
        signIn->transport.Update(now);
        logon::Result established = signIn->logon.Update(now);
        signIn->users.Update(now);
        LogStep();
        LogClockCorrection();
        LogMachineAccountRecovery();
        if (signInState == SignInState::SIGNING_IN)
            StepSignIn(established, now);
        else if (signInState == SignInState::SIGNED_IN && established != logon::Result::ESTABLISHED)
            FailSignIn(ResultOfSignIn(established, signIn->logon.GetServiceCode()), now);
        StepSessions(now);
        StepFriends(now);
        StepStatistics(now);
        StepMessages(now);
        StepProfiles(established, now);
        hasSlowWork = signIn->logon.BeginSlowWork();
    }
    RunSlowWork(hasSlowWork);
    RunFriendsDiskWork();
    RunProfileDiskWork();
    return signInState;
}

SignInState GetSignInState()
{
    return signInState;
}

Result GetSignInResult()
{
    return signInResult;
}

void SignOut()
{
    if (signIn == nullptr || signInState == SignInState::SIGNED_OUT)
        return;
    bool wasStanding = signInState != SignInState::FAILED;
    bool hasSlowWork = false;
    {
        ServiceLock lock;
        signIn->users.Stop();
        signIn->logon.SignOut();
        SetSignInState(SignInState::SIGNED_OUT, Result::SUCCESS);
        // A sign-in that failed has told the title of its end already, and its sessions ended with it.
        if (wasStanding) {
            PushResultEvent(EventKind::SIGN_IN_ENDED, Result::SUCCESS);
            EndSessionsOfSignIn(GetFrameTime(), true);
            EndFriendsOfSignIn();
            EndStatisticsOfSignIn();
            EndMessagesOfSignIn();
        }
        hasSlowWork = signIn->logon.BeginSlowWork();
    }
    // What the ended sign-in still had to write (a ticket to store, tickets the service wants deleted, the users'
    // lists) is written.
    RunSlowWork(hasSlowWork);
    RunFriendsDiskWork();
}

// The network's thread is taken off the sign-in's objects before they go, and what the sign-in ran on is closed
// without the lock: closing it waits for a name look-up that still runs.
void Shutdown()
{
    SignOut();
    ForgetProfiles();
    ForgetRegistration();
    if (signIn == nullptr)
        return;
    StopSessionStack();
    ForgetSessions();
    ForgetFriends();
    ForgetStatistics();
    ForgetMessages();
    delete signIn;
    signIn = nullptr;
    CloseServices();
}

SignedInUser GetUser(int port)
{
    SignedInUser user{};
    if (signInState != SignInState::SIGNED_IN || port < 0 || port >= PORT_COUNT)
        return user;
    ServiceLock lock;
    size_t index = static_cast<size_t>(port);
    const logon::UserInfo &info = signIn->logon.GetUsers()[index];
    if (info.userId == 0)
        return user;
    user.id = info.userId;
    user.gamertag = signIn->logon.GetAccount(index).gamertag;
    user.guestNumber = static_cast<uint8_t>(info.userFlags & logon::USER_FLAG_GUEST_MASK);
    user.mayUseVoice = (info.userFlags & USER_FLAG_VOICE_NOT_ALLOWED) == 0;
    user.mayPurchase = (info.userFlags & USER_FLAG_PURCHASE_NOT_ALLOWED) == 0;
    user.hasMessage = info.code == presence::CODE_USER_HAS_MESSAGE || signIn->users.GetUser(index).hasMessages;
    user.serviceCode = GetUserCode(index);
    user.needsAccountManagement = IsFailureCode(user.serviceCode);
    return user;
}

Result GetServiceStatus(Service service)
{
    if (signInState != SignInState::SIGNED_IN)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    uint32_t serviceId = logon::SERVICE_PRESENCE;
    if (service == Service::MATCHMAKING)
        serviceId = logon::SERVICE_MATCHMAKING;
    else if (service == Service::STATISTICS)
        serviceId = logon::SERVICE_STATISTICS;
    else if (service == Service::MESSAGES)
        serviceId = logon::SERVICE_MESSAGING;
    logon::ServiceInfo info = signIn->logon.GetService(serviceId);
    switch (info.state) {
    case logon::ServiceState::NOT_REQUESTED:
    case logon::ServiceState::REFUSED:
        return Result::SERVICE_NOT_GRANTED;
    case logon::ServiceState::NOT_ANSWERED:
        return Result::SERVICE_UNREACHABLE;
    case logon::ServiceState::GRANTED:
        // A service whose own association with its gateway was lost counts as reachable: the next request starts it again.
        return info.reachable ? Result::SUCCESS : Result::SERVICE_UNREACHABLE;
    }
    return Result::FAILED;
}

// --- What a user is doing

Result SetUserState(int port, const UserState &state)
{
    static_assert(MAX_STATE_DATA_BYTES == online::gateway::MAXIMUM_TITLE_DATA_BYTES);
    static_assert(sizeof(SessionId) == sizeof(presence::SessionId));
    if (port < 0 || port >= PORT_COUNT || state.data.size() > MAX_STATE_DATA_BYTES)
        return Result::INVALID_ARGUMENT;
    if (signInState != SignInState::SIGNED_IN)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    size_t index = static_cast<size_t>(port);
    const logon::UserInfo &info = signIn->logon.GetUsers()[index];
    if (info.userId == 0)
        return Result::NOT_SIGNED_IN;
    if ((info.userFlags & logon::USER_FLAG_GUEST_MASK) != 0)
        return Result::GUEST_NOT_ALLOWED;
    uint32_t flags = presence::STATE_ONLINE;
    if (state.playing)
        flags |= presence::STATE_PLAYING;
    if (state.joinable)
        flags |= presence::STATE_JOINABLE;
    if (state.voice)
        flags |= presence::STATE_VOICE;
    presence::SessionId session;
    std::memcpy(session.data(), state.session.bytes.data(), session.size());
    return signIn->users.SetUserState(index, flags, session, state.data) ? Result::SUCCESS : Result::FAILED;
}

// --- The connection

const char *DescribeNATType(NATType type)
{
    switch (type) {
    case NATType::UNKNOWN:
        return "unknown";
    case NATType::OPEN:
        return "open";
    case NATType::MODERATE:
        return "moderate";
    case NATType::STRICT:
        return "strict";
    }
    return "unknown";
}

NATType GetNATType()
{
    if (signInState != SignInState::SIGNED_IN)
        return NATType::UNKNOWN;
    ServiceLock lock;
    switch (signIn->logon.GetNATType()) {
    case logon::NATType::UNKNOWN:
        return NATType::UNKNOWN;
    case logon::NATType::OPEN:
        return NATType::OPEN;
    case logon::NATType::MODERATE:
        return NATType::MODERATE;
    case logon::NATType::STRICT:
        return NATType::STRICT;
    }
    return NATType::UNKNOWN;
}

// The upstream limit is the rate the title's packets to other consoles are held to (online/sessions/
// bandwidth_limit.h), as the Peers apply it.
ConnectionInfo GetConnectionInfo()
{
    ConnectionInfo info{};
    if (signInState != SignInState::SIGNED_IN)
        return info;
    ServiceLock lock;
    const online::gateway::ConsoleDescription &console = signIn->logon.GetConsoleDescription();
    std::memcpy(info.publicAddress.octets.data(), console.publicAddress.data(), info.publicAddress.octets.size());
    info.publicPort = console.publicPort;
    info.upstreamLimitBitsPerSecond = signIn->peers.GetBandwidthRate();
    return info;
}

// --- Events

bool NextEvent(Event *event)
{
    if (waitingEventCount == 0)
        return false;
    *event = waitingEvents[firstWaitingEvent];
    firstWaitingEvent = (firstWaitingEvent + 1) % waitingEvents.size();
    waitingEventCount--;
    return true;
}

// --- Diagnostics

void SetLogLevel(LogLevel level)
{
    logLevel = level;
}

const char *DescribeKeyExchangeOutcome(KeyExchangeOutcome outcome)
{
    switch (outcome) {
    case KeyExchangeOutcome::NONE:
        return "none has arrived";
    case KeyExchangeOutcome::ACCEPTED:
        return "accepted";
    case KeyExchangeOutcome::ANSWERED_AGAIN:
        return "answered again";
    case KeyExchangeOutcome::MALFORMED:
        return "malformed";
    case KeyExchangeOutcome::NOT_SIGNED_IN:
        return "this console is not signed in";
    case KeyExchangeOutcome::SESSION_NOT_REGISTERED:
        return "the session's key is not registered";
    case KeyExchangeOutcome::NO_CONNECTION:
        return "an answer to an exchange this console did not start";
    case KeyExchangeOutcome::WRONG_STATE:
        return "an answer for a connection that waits for none";
    case KeyExchangeOutcome::WRONG_EXCHANGE:
        return "an answer to another exchange";
    case KeyExchangeOutcome::INVALID_SENDER:
        return "the sender names itself as no console does";
    case KeyExchangeOutcome::WRONG_KEY:
        return "the session's keys differ";
    case KeyExchangeOutcome::OWN_ADDRESS_DIFFERS:
        return "it names another address as this console's";
    case KeyExchangeOutcome::SENDER_UNREACHABLE:
        return "the sender's address cannot be reached";
    case KeyExchangeOutcome::OLD_MESSAGE:
        return "older than one already accepted";
    case KeyExchangeOutcome::IGNORED:
        return "ignored: this console's own exchange stands";
    case KeyExchangeOutcome::TABLE_FULL:
        return "no room for another console";
    case KeyExchangeOutcome::FAILED:
        return "a key could not be computed";
    }
    return "unknown";
}

Diagnostics GetDiagnostics()
{
    Diagnostics diagnostics{};
    diagnostics.eventsDropped = droppedEventCount;
    if (signIn == nullptr)
        return diagnostics;
    LockTimes lockTimes = GetLockTimes();
    diagnostics.longestLockHoldMicroseconds = static_cast<uint32_t>(lockTimes.longestHold.count());
    diagnostics.longestNetworkWaitMicroseconds = static_cast<uint32_t>(lockTimes.longestNetworkWait.count());
    NetworkThreadStack stack = GetNetworkThreadStack();
    diagnostics.networkStackUsedBytes = static_cast<uint32_t>(stack.deepestBytes);
    diagnostics.networkStackBytes = static_cast<uint32_t>(stack.stackBytes);
    ServiceLock lock;
    bool hasEnded = signInState == SignInState::FAILED;
    diagnostics.ticketDatagramsSent = signIn->logon.GetKerberosDatagramCount();
    diagnostics.gatewayDatagramsSent = signIn->logon.GetGatewayDatagramCount();
    diagnostics.packetsSent = signIn->logon.GetSentPacketCount();
    diagnostics.gatewayResponsesDropped = signIn->logon.GetDroppedResponseCount();
    diagnostics.pulseRepliesReceived = signIn->users.GetPulseReplyCount() - pulseRepliesAtStart;
    diagnostics.pulseRepliesDropped = signIn->users.GetMalformedPulseReplyCount() - malformedPulseRepliesAtStart;
    diagnostics.serviceCode = hasEnded ? endedServiceCode : signIn->logon.GetServiceCode();
    diagnostics.detailCode = hasEnded ? endedDetailCode : signIn->logon.GetDetailCode();
    diagnostics.ticketServerError = hasEnded ? endedTicketServerError : signIn->logon.GetServerErrorCode();
    diagnostics.ignoredTicketServerErrors = signIn->logon.GetIgnoredErrorCount();
    diagnostics.ignoredTicketServerErrorCode = signIn->logon.GetIgnoredErrorCode();
    diagnostics.clockSkewErrors = signIn->logon.GetClockSkewErrorCount();
    diagnostics.clockSkewSeconds = static_cast<int32_t>(std::clamp<int64_t>(signIn->logon.GetClockCorrectionSeconds(), INT32_MIN, INT32_MAX));
    diagnostics.clockCorrected = signIn->logon.GetClockCorrectionCount() > 0;
    diagnostics.machineAccountRecoveryTried = signIn->logon.WasMachineAccountRecoveryTried();
    diagnostics.machineAccountCreated = signIn->logon.WasMachineAccountCreated();
    diagnostics.machineAccountRestored = signIn->logon.WasMachineAccountRestored();
    diagnostics.machineAccountCopiesTried = static_cast<uint8_t>(std::min<uint32_t>(signIn->logon.GetMachineCopiesTried(), UINT8_MAX));
    diagnostics.ticketRepliesNotUnderstood = signIn->logon.GetUnusableReplyCount();
    diagnostics.ticketReplyNotUnderstoodType = signIn->logon.GetUnusableReplyType();
    std::string_view machineDomain = signIn->logon.GetStoredMachineDomain();
    std::copy_n(machineDomain.begin(), std::min(machineDomain.size(), diagnostics.machineAccountDomain.size() - 1),
                diagnostics.machineAccountDomain.begin());
    const sessions::ExchangeTrace &trace = signIn->peers.GetExchangeTrace();
    diagnostics.keyExchangesReceived = trace.count;
    diagnostics.keyExchangesDropped = signIn->peers.GetDroppedMessageCount();
    diagnostics.lastKeyExchange = OutcomeOfExchange(trace.outcome);
    return diagnostics;
}

}  // namespace xodk::live
