// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Xbox Live for a title: signing the console's stored users in to the online service the console is set up for,
// telling the service what each user is doing, and learning what happened since the last frame. The service is the
// one the console's network settings lead to; a title names no server. Sessions between consoles are in
// <xodk/live/sessions.hpp>, friends and invitations in <xodk/live/friends.hpp>, text messages in
// <xodk/live/messages.hpp>, leaderboards in <xodk/live/statistics.hpp>. The C API is <xodk/live/live.h>.
//
//     std::array<live::StoredUser, live::MAX_STORED_USERS> stored;
//     size_t count = live::GetStoredUsers(stored);
//     live::SignInOptions options;
//     options.players[0].user = stored[0].id;
//     live::Result started = live::StartSignIn(options);
//     ...each frame:
//     if (live::Update() == live::SignInState::SIGNED_IN)
//         ...
//
// One sign-in exists at a time. Every function here is called from the thread that calls Update; none waits for the
// service, and none calls back into the title.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <xodk/network/network.hpp>

namespace xodk::live {

// --- Results

// Why a call or a request did not do what was asked. One set for the whole Live API.
enum class Result : uint8_t {
    SUCCESS,
    RUNNING,               // a request's state while it is under way
    BUSY,                  // a request of this kind runs already
    INVALID_ARGUMENT,
    NOT_SIGNED_IN,         // the call needs a sign-in, or this port has no signed-in user
    GUEST_NOT_ALLOWED,     // the service does not take this from a guest
    NO_NETWORK,            // no cable, or no address
    NO_ACCOUNT,            // the user is not stored on this console
    WRONG_PASSCODE,        // the user has a pass code, and the inputs given are not it
    SERVICE_UNREACHABLE,   // the service's servers did not answer
    SERVERS_BUSY,          // the service asks to try again later
    UPDATE_REQUIRED,       // the service refuses this version of the title
    USER_REFUSED,          // the service does not know a user, or refuses the account
    CONNECTION_LOST,       // the service stopped answering, or dropped the console
    SIGNED_IN_ELSEWHERE,   // the service dropped the console because a user signed in on another one
    SERVICE_NOT_GRANTED,   // the sign-in did not ask for the service, or the users may not use it
    SERVICE_FAILED,        // the service answered with a failure of its own: GetServiceCode has it
    THROTTLED,             // the service asked for this kind of request to wait
    TIMED_OUT,             // a request got no answer in 30 seconds (a profile request: 180)
    TOO_LARGE,             // the request does not fit one message, or a buffer is too small for its reply
    NOT_REGISTERED,        // the session's key is not registered
    ALREADY_REGISTERED,
    TABLE_FULL,            // no room for another session key, console, lookup or friend
    OUT_OF_MEMORY,
    FAILED,                // anything else
    NOT_IN_LIST,           // the user named is not in the friends list
    ALREADY_IN_LIST,       // the user named is a friend already
    NO_FREE_SLOT,          // the hard disk has no account slot left for another profile
    STORAGE_FAILED,        // a profile request: the service made or returned the account, and the console did not store it
    CANCELLED,             // the request was cancelled by the title
    INVALID_REPLY,         // the service's reply was not understood: no code of the service's, and nothing was taken from it
    CONSOLE_NOT_REGISTERED,  // the service does not know this console or refused its keys, or it answers a user and gives
                             // the console no machine account (Diagnostics::machineAccountRecoveryTried)
    CONSOLE_KEYS_REFUSED,    // a console registration: the service knows this console's serial number with other keys
    KEY_REFUSED,             // a console registration: the service does not take the registration or recovery key given
    FIELD_REFUSED,           // a request to a service's registration interface: the service refused a field of the request
    NO_CONSOLE_CREDENTIALS,  // a console registration, or a sign-in that needs a machine account: a console its kernel
                             // reports as a development kit, or one without a serial number of 12 digits or an online
                             // key, has nothing of its own to register or to ask for a machine account with
    CLOCK_SKEW,              // the service refuses the console's date and time, and setting the clock from the service's
                             // answer did not help or its time was not usable: GetDiagnostics has the figures
};

[[nodiscard]] const char *DescribeResult(Result result);

// The service's own 32-bit code of what failed last with SERVICE_FAILED, the sign-in or a session, friends or
// leaderboard request on it, for a log or a support screen; 0 from the start of each sign-in until one does. A
// profile request's code is not this one: GetProfileServiceCode (profiles.hpp) has it.
[[nodiscard]] uint32_t GetServiceCode();

// --- Users

inline constexpr int PORT_COUNT = 4;           // controller ports, and so signed-in users
inline constexpr size_t MAX_STORED_USERS = 8;  // accounts on the hard disk
inline constexpr size_t GAMERTAG_BYTES = 16;   // 15 characters and the terminating zero

// A user's id at the service.
using UserId = uint64_t;

// An account stored on the console. A title never sees the account's key.
struct StoredUser {
    UserId id;
    std::array<char, GAMERTAG_BYTES> gamertag;
    bool requiresPasscode;  // the user set a pass code, which the title asks for and hands to StartSignIn
};

// The accounts on the console's hard disk, the one that started a sign-in last first, as the dashboard lists them;
// accounts that never signed in on this console follow in the order of the disk's account slots. Every StartSignIn
// that gets under way counts, whatever becomes of the sign-in. Returns how many. Reads the disk: call it once, not
// each frame.
[[nodiscard]] size_t GetStoredUsers(std::span<StoredUser> users);

inline constexpr size_t DOMAIN_BYTES = 20;  // an account's domain, with its terminating zero
inline constexpr size_t REALM_BYTES = 24;   // its Kerberos realm, with its terminating zero

// What the console's hard disk holds of a stored user, for a dashboard's profile screen. The account's key is never
// part of it, and neither are the pass code's inputs.
struct StoredUserDetails {
    UserId id;
    std::array<char, GAMERTAG_BYTES> gamertag;
    bool requiresPasscode;
    std::array<char, DOMAIN_BYTES> domain;  // the service's domain the account signs in at
    std::array<char, REALM_BYTES> realm;    // and its Kerberos realm
    uint8_t slot;                           // the account slot of the hard disk that holds it: 0 to MAX_STORED_USERS - 1
    uint64_t lastSignInTime;                // when the user last started a sign-in on this console, in 100 ns units since
                                            // 1601 (a FILETIME) by the console's clock; 0: never, or the time is not kept
};

// The details of a stored user, from the account record GetStoredUsers lists: a record whose signature verifies with
// this console's key. SUCCESS; NO_ACCOUNT, with details all zeros, when no slot holds a whole record of the user.
// Reads the disk.
[[nodiscard]] Result GetStoredUserDetails(UserId user, StoredUserDetails *details);

// The console's own account at the service, as the console stores it: the machine account a sign-in presents after
// the users' accounts. A console holds one, the one written last (Diagnostics::machineAccountRestored).
struct ConsoleAccount {
    std::array<char, GAMERTAG_BYTES> name;  // as presented, "SN." and the serial number for a retail console
    std::array<char, DOMAIN_BYTES> domain;  // the domain of the service that issued it
};

// Reads the stored machine account's name and domain, for a dashboard's screen; its key stays where it is. SUCCESS;
// NO_ACCOUNT, with account all zeros, when the console stores none (or one whose signature does not verify with this
// console's key, which a sign-in takes for none too); FAILED when the disk could not be read. Needs no sign-in and
// no network, and reads the disk: not a call for each frame.
[[nodiscard]] Result GetConsoleAccount(ConsoleAccount *account);

// Makes the console's stored machine account the one of the service with this domain (the domain the service writes
// into its users' accounts), from the copies the sign-ins keep: for a dashboard that switches the console to another
// service, so that the title started next, whatever its sign-in code, presents that service's account. SUCCESS when
// the stored account has this domain already, or is the copy kept for it, and nothing was written; SUCCESS too when
// the kept copy was written into the store, with the record it displaced kept as a copy. NO_ACCOUNT when no copy is
// kept for the domain: nothing changes. INVALID_ARGUMENT for a domain that is empty or longer than an account holds; BUSY while a sign-in is
// under way or a profile request runs; FAILED when the disk could not be read or written. Needs no sign-in and no
// network, and reads and writes the disk: not a call for each frame.
[[nodiscard]] Result UseConsoleAccount(std::string_view domain);

// A machine account a service gave the console by other means than a sign-in's own request for one (a registration
// over the service's web interface, say).
struct NewConsoleAccount {
    uint64_t id;              // the machine's id at the service; not 0
    std::string_view name;    // as the console presents it, "SN." and the serial number: 1 to 15 bytes
    std::string_view domain;  // the service's domain: 1 to 19 bytes
    std::string_view realm;   // the Kerberos realm the service's accounts use: 1 to 23 bytes
    std::array<std::byte, 16> key;  // the account's key, in the clear; not all zeros. The caller wipes its copy
};

// Writes the account into the console's store as its machine account, as a sign-in writes one a service newly gave:
// signed and with its key encrypted under the hard-disk key, and with the record it displaces kept among the machine
// accounts the sign-ins keep. Nothing proves the account here: StartConsoleAccountRequest does. SUCCESS;
// INVALID_ARGUMENT for an id of 0, a key of zeros or a text that is empty or too long; BUSY while a sign-in is under
// way or a profile or console account request runs; FAILED when the disk could not be written. The key is neither
// logged nor kept in memory after the call.
[[nodiscard]] Result StoreConsoleAccount(const NewConsoleAccount &account);

// Whether this console holds a machine account of the service with this domain: the stored one, or a copy the sign-ins
// keep. For a dashboard that offers DeleteConsoleAccount. Reads the disk.
[[nodiscard]] bool HasConsoleAccount(std::string_view domain);

// Removes the machine account of the service with this domain from this console, for a dashboard that unregisters the
// console: the stored one when it is that service's, written over so that no key stays on the disk, the copies kept
// for the service, and every kept sign-in ticket. The console is then as it was before it first signed in there: the
// next sign-in or StartConsoleAccountRequest at the service asks for a new account. The service is not told, and the
// users' accounts stay (DeleteStoredUser). SUCCESS; NO_ACCOUNT when the console holds none of that service's, and
// nothing was written; INVALID_ARGUMENT for a domain that is empty or longer than an account holds; BUSY while a
// sign-in is under way or stands, or a profile or console account request runs; FAILED when the disk could not be read
// or written. Reads and writes the disk.
[[nodiscard]] Result DeleteConsoleAccount(std::string_view domain);

// Starts a request that makes the console's stored machine account the one of the service the console's DNS servers
// lead to, with no user: for a dashboard that has switched the console's service, so that the console's account is
// right before a profile is opened or a title started. The console presents its stored machine account to the
// service's authentication server and ends there: no service ticket is asked for and no gateway spoken to. When the
// service does not accept the account, the machine accounts the sign-ins keep are tried and then the service is asked
// for a new one, as in any sign-in (Diagnostics, machineAccountRecoveryTried); an account that works is stored and
// kept for its service, and a record it displaces is kept too. SUCCESS: under way; stepped by Update, it ends with a
// CONSOLE_ACCOUNT_REQUEST_DONE event and GetConsoleAccountRequestResult: SUCCESS, the stored account is the service's
// (it was already when Diagnostics::machineAccountRecoveryTried is false; else a kept one was put in its place, or,
// with machineAccountCreated, a new one); CONSOLE_NOT_REGISTERED, the service is there and gives this console no
// account; NO_CONSOLE_CREDENTIALS; SERVICE_UNREACHABLE, no server answered; CLOCK_SKEW; CANCELLED. Not started: BUSY
// while a sign-in is under way or stands, or a profile request or another such request runs; NO_NETWORK;
// OUT_OF_MEMORY. While it runs, StartSignIn and the profile requests answer BUSY: cancel it first.
[[nodiscard]] Result StartConsoleAccountRequest();
[[nodiscard]] Result GetConsoleAccountRequestResult();

// Ends the request at once: its result is CANCELLED and no event comes. A machine account already written into the
// console's store stays, with the record it displaced among the kept copies; one that was still on trial is dropped.
void CancelConsoleAccountRequest();

// Removes a stored user from this console, for a dashboard's profile screen: every account slot that holds the user is
// written over, so that no record and no key stays on the disk, and freed; then the files kept beside the accounts
// drop what is the user's (its sign-in time, its friends list and its mute list) and every kept sign-in ticket, the
// other users' too (ClearKeptTickets). The account lives on at its service, which is the only place it can be
// recovered from; an invitation the user accepted for another title stays until that title takes it. SUCCESS: the
// user is gone from GetStoredUsers; a kept file that could not be cleared as well is named in the log (LogLevel::STATES).
// NO_ACCOUNT: the user is not stored, and nothing was written. BUSY while a sign-in is under way or stands (SIGNING_IN,
// SIGNED_IN): sign out first; BUSY also while a profile request runs (profiles.hpp). FAILED when the disk refuses a
// write. Reads and writes the disk.
[[nodiscard]] Result DeleteStoredUser(UserId user);

// The four inputs of a pass code, each one of these. The values are the ones an account stores.
enum class PasscodeInput : uint8_t {
    DPAD_UP = 1,
    DPAD_DOWN,
    DPAD_LEFT,
    DPAD_RIGHT,
    X,
    Y,
    LEFT_TRIGGER = 9,
    RIGHT_TRIGGER,
};

inline constexpr size_t PASSCODE_INPUTS = 4;

// Whether the four inputs are the stored user's pass code, for a screen that says so before it signs the user in. The
// check is local; the code never leaves the console. True for a stored user without a pass code, false for a user
// that is not stored. Reads the disk.
[[nodiscard]] bool CheckPasscode(UserId user, std::span<const PasscodeInput, PASSCODE_INPUTS> inputs);

// --- Signing in

// The services a title uses. Presence, which friends, invitations and the mute list run on, comes with every sign-in;
// the sign-in's options ask for the other two.
enum class Service : uint8_t {
    MATCHMAKING,
    STATISTICS,
    PRESENCE,
    MESSAGES,
};

// Who plays on a controller port.
struct Player {
    UserId user = 0;                 // a stored user's id; 0: nobody on this port, or a guest
    std::optional<int> guestOfPort;  // a guest of the user on that port (0 to 3), user staying 0; none: the user itself
    std::array<PasscodeInput, PASSCODE_INPUTS> passcode{};  // the user's pass code as the player entered it, the first
                                                            // input first; read only for a user that has one
};

struct SignInOptions {
    std::array<Player, PORT_COUNT> players{};  // by controller port, the first port first
    bool matchmaking = true;                   // ask for the matchmaking service
    bool statistics = false;                   // ask for the statistics service
};

// The title a service is told the console runs.
struct ServiceTitle {
    static constexpr uint32_t EVERY_REGION = 0x80000007;

    uint32_t id = 0;                  // as XODK_TITLE_ID makes it: XO-100 is 0x584F0064
    uint32_t version = 0;
    uint32_t regions = EVERY_REGION;  // bits: 1 North America, 2 Japan, 4 the rest of the world, 0x80000000 manufacturing

    bool operator==(const ServiceTitle &other) const = default;
};

// Sets the title that sign-ins, profile requests and console account requests started from now on name to the service;
// none, as at the start: the running title, from its XBE's certificate. For a dashboard whose services each know it by
// another ID. What runs already keeps the title it started with.
void SetServiceTitle(const std::optional<ServiceTitle> &title);

enum class SignInState : uint8_t {
    SIGNED_OUT,  // no sign-in, or SignOut was called
    SIGNING_IN,
    SIGNED_IN,
    FAILED,      // GetSignInResult says why; SignOut or StartSignIn leaves it
};

// Starts signing the players in. SUCCESS: under way, Update says how it goes (90 seconds at most). INVALID_ARGUMENT
// (the same user on two ports, a guest without its user, no player), NO_ACCOUNT, WRONG_PASSCODE or BUSY (a profile
// request runs, profiles.hpp): nothing was started, and a sign-in that stands stays as it is. Otherwise a sign-in that stands is signed out first, and
// NO_NETWORK, OUT_OF_MEMORY or FAILED (the network's stack did not take Live's interface for secure addresses) say
// that the new one was not started. The first call takes the memory Live needs and starts the network when it is not
// running, with the console's settings, which waits up to 10 seconds for a DHCP address: a title that must not stall
// starts the network itself first (network::Initialize).
[[nodiscard]] Result StartSignIn(const SignInOptions &options);

// One step of everything Live does: call it once a frame, signed in or not. Returns the sign-in's state.
SignInState Update();

[[nodiscard]] SignInState GetSignInState();

// Why the sign-in failed or ended; SUCCESS while signed in and after SignOut, RUNNING while signing in.
[[nodiscard]] Result GetSignInResult();

// Ends the sign-in: the service and every console the title is connected to are told, and the requests under way end
// with NOT_SIGNED_IN. Registered session keys stay.
void SignOut();

// Signs out and frees the memory Live took, registered session keys included. StartSignIn takes it again. The network
// keeps running: a title that shuts the network down calls this first.
void Shutdown();

// Clears the sign-in tickets the console keeps on its hard disk, every user's and every title's, so that the next
// sign-in asks the ticket servers its DNS servers name: for a console moved to another service. The other files kept
// beside them (the users' sign-in times, the friends and mute lists, an accepted invitation) are not touched. It
// needs no sign-in, no network and no StartSignIn before it, and reads and writes the disk: not a call for each frame.
// SUCCESS also when no ticket was kept; BUSY while a sign-in is under way (SIGNING_IN) or a profile request runs
// (profiles.hpp), which read and write them;
// OUT_OF_MEMORY; FAILED when a ticket file is damaged (it is left as it is) or cannot be written. A sign-in that
// stands goes on with the tickets it holds in memory.
[[nodiscard]] Result ClearKeptTickets();

// Removes the machine accounts the sign-ins keep on the hard disk beside the tickets: the one that worked at each
// service, and the ones the console's store held when another took their place (Diagnostics::machineAccountRestored
// says what they are for). ClearKeptTickets and DeleteStoredUser leave them. The console's own machine account stays,
// and the next good sign-in keeps it again. For a console that changes hands, or a service that moved its consoles to
// new accounts. Needs no sign-in and no network, and writes the disk. SUCCESS also when none was kept; BUSY while a
// sign-in is under way or a profile request runs; FAILED when the file cannot be removed.
[[nodiscard]] Result ClearKeptMachineAccounts();

// A user of the sign-in.
struct SignedInUser {
    UserId id;                    // 0: nobody is signed in on this port; a guest has its user's id
    std::array<char, GAMERTAG_BYTES> gamertag;
    uint8_t guestNumber;          // 0: the user itself; 1 to 3: a guest of that user
    bool mayUseVoice;
    bool mayPurchase;
    bool hasMessage;              // the service has a message for the user to read in the dashboard
    bool needsAccountManagement;  // the service answered the sign-in with a failure code for this user: see below
    uint32_t serviceCode;         // the service's own code for the user at sign-in: 0 when it named none
};

// The user on a controller port (0 to 3). id is 0 for an empty port and while not signed in. A user the service
// flags with a failure code (needsAccountManagement) is signed in like the others: the service knows the user as
// online, the user's state can be set and the user counts in sessions. What the code calls for is the title's part:
// tell the player that the account needs attention and offer the dashboard's account management, and take the user
// out of online play when the title does not want a flagged account in it. serviceCode has the code for a log or a
// support screen.
[[nodiscard]] SignedInUser GetUser(int port);

// SUCCESS when the service can be used; NOT_SIGNED_IN; SERVICE_NOT_GRANTED when the sign-in did not ask for it or the
// service refused it; SERVICE_UNREACHABLE when the service gave no answer about it.
[[nodiscard]] Result GetServiceStatus(Service service);

// --- What a user is doing

inline constexpr size_t MAX_STATE_DATA_BYTES = 32;

// The id the matchmaking service gives a session (sessions.hpp).
struct SessionId {
    std::array<uint8_t, 8> bytes;

    friend constexpr bool operator==(const SessionId &, const SessionId &) = default;
};

// What friends see of a user. Live names the users to the presence service by itself during the sign-in, in a
// request that carries no state, and publishes each as online when the title is signed in; the title says the rest.
struct UserState {
    bool playing = false;             // in play, not in the title's menus
    bool joinable = false;            // friends may join the session
    bool voice = false;               // the user has a voice headset
    SessionId session{};              // the session the user is in; zeros: none
    std::span<const std::byte> data;  // up to MAX_STATE_DATA_BYTES the title's own screens understand; a service may
                                      // pass only the first 8 on to friends
};

// Sets the state of the user on a port. It reaches the service with the next pulse (within 5 seconds) and friends when
// they next ask. INVALID_ARGUMENT for too much data or a port that does not exist, NOT_SIGNED_IN, GUEST_NOT_ALLOWED.
[[nodiscard]] Result SetUserState(int port, const UserState &state);

// --- The connection

// How the console's network lets other consoles reach it. The sign-in works it out before the title is signed in.
enum class NATType : uint8_t {
    UNKNOWN,  // not signed in
    OPEN,     // also when the service gave the console nothing to test its NAT with
    MODERATE,
    STRICT,
};

[[nodiscard]] const char *DescribeNATType(NATType type);
[[nodiscard]] NATType GetNATType();

// The console as the service sees it: for a diagnostics screen. All zeros while not signed in.
struct ConnectionInfo {
    network::Ipv4Address publicAddress;
    uint16_t publicPort;
    uint32_t upstreamLimitBitsPerSecond;  // what the title may send to other consoles (below); 0: no limit
};

// The console's public address and the limit on its sending. The service may limit what a title sends to the other
// consoles of its sessions, all of them together: a datagram or a stream's segment that goes beyond the rate, after
// a burst of a few seconds, is dropped as it leaves, and the socket's send reports success all the same. A stream
// sends its dropped segment again by itself; a datagram is lost like any other. A title that sends at a steady rate
// below the limit loses nothing to it.
[[nodiscard]] ConnectionInfo GetConnectionInfo();

// --- Events

enum class EventKind : uint8_t {
    SIGNED_IN,
    SIGN_IN_ENDED,          // result: why (SUCCESS after SignOut)
    SESSION_REQUEST_DONE,   // result, session: a create, update or delete of a session ended (sessions.hpp)
    SEARCH_DONE,            // result
    QUALITY_LOOKUP_DONE,    // lookup
    CONSOLE_CONNECTED,      // console: its secure address
    CONSOLE_LOST,           // console
    FRIENDS_CHANGED,        // port: the user's friends list has changed (friends.hpp)
    INVITE_RECEIVED,        // port: an invitation to a session has arrived for the user
    FRIENDS_REQUEST_DONE,   // port, result: a change the user asked for ended
    STATISTICS_DONE,        // result: a write, a read, a leaderboard page or a reset ended (statistics.hpp)
    HOSTED_SESSION_ADVERTISED,  // session: after a new sign-in, Live advertised a session the console hosts again
    HOSTED_SESSION_LOST,        // result, session: it could not; the console no longer hosts the session
    GAMERTAG_REQUEST_DONE,      // port, result: the user's friend request by gamertag ended (friends.hpp)
    PROFILE_REQUEST_DONE,       // result: a profile's creation or recovery or a gamertag check ended (profiles.hpp)
    REGISTRATION_REQUEST_DONE,  // result: a request to a service's registration interface ended (registration.hpp)
    CONSOLE_ACCOUNT_REQUEST_DONE,  // result: StartConsoleAccountRequest's request ended
    MESSAGES_CHANGED,           // port, result: the user's inbox was fetched, or could not be (messages.hpp)
    MESSAGES_REQUEST_DONE,      // port, result: a request about the user's messages ended
};

// What happened. The fields a kind does not name are 0.
struct Event {
    EventKind kind;
    Result result;
    int port;
    uint32_t lookup;               // a quality lookup's number
    network::Ipv4Address console;  // another console's secure address
    SessionId session;             // a session the console hosts
};

inline constexpr size_t MAX_WAITING_EVENTS = 32;

// The next thing that happened, oldest first; false when there is none. Call it until it returns false after Update.
// The MAX_WAITING_EVENTS newest are kept; a title that never calls it loses nothing else, since every event's fact
// can also be asked for.
[[nodiscard]] bool NextEvent(Event *event);

// --- Diagnostics

// What Live writes to the debug output (<xodk/debug/output.hpp>), each line starting "live: ".
enum class LogLevel : uint8_t {
    NONE,    // nothing: the default
    STATES,  // a line for each change of the sign-in's state, with the service's codes behind a failure
    STEPS,   // and a line for each step a sign-in takes and each event
};

void SetLogLevel(LogLevel level);

// What became of a key-exchange message another console sent (sessions.hpp): the first thing to look at when two
// consoles do not connect.
enum class KeyExchangeOutcome : uint8_t {
    NONE,                    // none has arrived
    ACCEPTED,                // a joining console's message was answered, or a host's answer made the connection
    ANSWERED_AGAIN,          // a repeat of a message this console was answering already
    MALFORMED,
    NOT_SIGNED_IN,           // this console is not signed in
    SESSION_NOT_REGISTERED,  // a joining console's message for a session whose key is not registered here
    NO_CONNECTION,           // an answer to an exchange this console did not start
    WRONG_STATE,             // an answer for a connection that waits for none
    WRONG_EXCHANGE,          // an answer to another exchange, or for another session
    INVALID_SENDER,          // the sender names itself in a way no console does
    WRONG_KEY,               // its authentication failed: the two consoles hold different keys for the session
    OWN_ADDRESS_DIFFERS,     // it names another console address as this console's than the one this console has now
    SENDER_UNREACHABLE,      // the sender's console address has no usable local or public part
    OLD_MESSAGE,             // older than one already accepted from the sender
    IGNORED,                 // both consoles started an exchange, and this console's stands
    TABLE_FULL,              // no room for another console
    FAILED,                  // a key could not be computed
};

[[nodiscard]] const char *DescribeKeyExchangeOutcome(KeyExchangeOutcome outcome);

// Counters of the sign-in under way, and of the last one once it ended: for a diagnostics screen or a log.
struct Diagnostics {
    uint32_t ticketDatagramsSent;      // to the service's ticket servers
    uint32_t gatewayDatagramsSent;     // to the service's gateway: the key exchange and every packet after it
    uint32_t packetsSent;              // of those, packets on the connection the key exchange made
    uint32_t gatewayResponsesDropped;  // answers to the key exchange that did not check out
    uint32_t pulseRepliesReceived;     // the gateway's answers to the pulses that keep the connection
    uint32_t pulseRepliesDropped;      // of those, the ones that were malformed
    uint32_t eventsDropped;            // events lost since the first sign-in because NextEvent was not called
    uint32_t serviceCode;              // how the sign-in ended, as the service's own client library names it
    uint32_t detailCode;               // that library's code for the cause, or 0
    int32_t ticketServerError;         // the Kerberos error (RFC 4120) that ended the sign-in, or 0
    uint32_t keyExchangesReceived;     // key-exchange messages from other consoles, since the first sign-in
    uint32_t keyExchangesDropped;      // of those and of the requests that travel with them, the ones that failed a check
    KeyExchangeOutcome lastKeyExchange;  // what became of the last one that arrived
    uint32_t longestLockHoldMicroseconds;     // the longest a Live call has held the network's lock, live::Update included
    uint32_t longestNetworkWaitMicroseconds;  // the longest the network's thread has waited for that lock, whoever held it
    uint32_t networkStackUsedBytes;           // the most of its stack the network's thread has used since the network started
    uint32_t networkStackBytes;               // that stack's size: one that overflows stops the console without a bug check
    uint32_t ignoredTicketServerErrors;       // error messages of the ticket servers that were not acted on, because they
                                              // do not name the request they answer: such a request runs to its time-out
    int32_t ignoredTicketServerErrorCode;     // the Kerberos error code of the last of them, or 0
    uint32_t clockSkewErrors;                 // the last sign-in: the ticket servers' answers that the console's time is too
                                              // far from theirs (Kerberos error 37), each of which names the service's time
    int32_t clockSkewSeconds;                 // the seconds the console's clock was off by before it was set from those
                                              // answers: the console's time minus the service's, so negative for a clock behind
    bool clockCorrected;                      // the console's system clock was set from the service's time in the last sign-in
    bool machineAccountRecoveryTried;         // the last sign-in turned from its machine account, another service's it
                                              // seems: the service is there (it answered a user, or sent the machine's
                                              // request datagrams the sign-in cannot accept) and gave that request no
                                              // reply to accept. Kept machine accounts were tried, then the service
                                              // asked for a new one
    bool machineAccountCreated;               // the last sign-in stored a machine account the service newly gave the console
    bool machineAccountRestored;              // before its first exchange the last sign-in wrote the machine account kept
                                              // for the users' domain back into the console's store, which held another
    uint8_t machineAccountCopiesTried;        // kept machine accounts without a service that the last sign-in tried
    uint8_t ticketReplyNotUnderstoodType;     // the first byte of the last of the replies counted below (0x7E: an error message)
    uint32_t ticketRepliesNotUnderstood;      // datagrams of the ticket servers that the last sign-in could not use and
                                              // counted as no answer: the server did answer, in a form of its own
    std::array<char, DOMAIN_BYTES> machineAccountDomain;  // the domain of the machine account the console's store held
                                                          // for the last sign-in; empty for none. One that is not the
                                                          // users' domain says the console was set up for another service
};

[[nodiscard]] Diagnostics GetDiagnostics();

}  // namespace xodk::live
