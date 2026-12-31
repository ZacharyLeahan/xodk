// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Xbox Live's title-facing API (<xodk/live/live.hpp>, <xodk/live/sessions.hpp>, <xodk/live/friends.hpp>,
// <xodk/live/statistics.hpp>, <xodk/live/profiles.hpp> and their C headers) on the build machine. A title's calls run
// against the sign-in's simulated service (tests/online_logon_host/simulated_service.h) with the simulated presence,
// matchmaking and
// statistics services behind its gateway (tests/online_presence_host/simulated_presence.h,
// tests/online_matchmaking_host/simulated_matchmaking.h, tests/online_statistics_host/simulated_statistics.h) and a
// second console written from the
// message formats alone (tests/online_sessions_host/simulated_console.h): this file takes the place of the live
// area's console side (src/live/services.h) and hands the API a console whose hard disk holds three accounts, one of
// them with a pass code, and a network stack that notes the packets it is handed. Every check looks at what a title
// sees (results, states, users, events, counters) and at what the service and the other console saw. c_checks.c does
// the same through the C API.

#define SUITE_NAME "live_host"

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <xodk/crypto/base64.hpp>
#include <xodk/crypto/cipher.hpp>
#include <xodk/crypto/hash.hpp>
#include <xodk/live/friends.h>
#include <xodk/live/friends.hpp>
#include <xodk/live/live.h>
#include <xodk/live/live.hpp>
#include <xodk/live/profiles.h>
#include <xodk/live/profiles.hpp>
#include <xodk/live/registration.h>
#include <xodk/live/registration.hpp>
#include <xodk/live/sessions.h>
#include <xodk/live/sessions.hpp>
#include <xodk/live/messages.h>
#include <xodk/live/messages.hpp>
#include <xodk/live/statistics.h>
#include <xodk/live/statistics.hpp>
#include "c_checks.h"
#include "live/services.h"
#include "live/sign_in.h"
#include "online/presence/friends.h"
#include "online/presence/list_cache.h"
#include "online/sessions/socket_interface.h"
#include "service_test.h"
#include "simulated_console.h"
#include "simulated_matchmaking.h"
#include "simulated_messages.h"
#include "simulated_statistics.h"

namespace {

using live::EventKind;
using live::SignInState;

// --- The console and the service a test runs against

struct Rig;

// The rig of the test that runs, which the live area's services lead to; null between tests.
Rig *activeRig = nullptr;

// What the services were asked and told: whether they are open, how often they were opened and closed, the lines of
// the log, and whether the network starts.
bool areServicesOpen = false;
int openCount = 0;
int closeCount = 0;
std::vector<std::string> logLines;
bool networkStarts = true;

// The sessions' place on the network stack: whether it can be taken, and how often it was taken and given back.
bool stackStarts = true;
int stackStartCount = 0;
int stackStopCount = 0;

// The lock of the live area's services: how many locks stand, how often it was taken, and how many datagrams the
// console sent without it. It is a real lock, as the network's lock is on a console: a test's second thread takes it
// in the network thread's place. The longest time the title's thread held it is measured.
int lockDepth = 0;
int lockCount = 0;
int unlockedSendCount = 0;
std::mutex servicesMutex;
std::chrono::steady_clock::time_point lockTaken;
std::chrono::microseconds longestLockHold{0};

// A hard disk that takes its time: each read or write of a stored record or a cache file waits this long, and says
// while it does. Zero for a disk that answers at once.
std::chrono::milliseconds diskDelay{0};
std::atomic<bool> isDiskBusy{false};
std::atomic<int> diskOperationCount{0};

// The cache files as the live area reads and writes them: how often each kind was read and written, how many of those
// calls came with the lock held, and whether a write fails.
std::array<int, ticket_cache::CACHE_KIND_NUMBERS> cacheReadCounts{};
std::array<int, ticket_cache::CACHE_KIND_NUMBERS> cacheWriteCounts{};
int lockedCacheCallCount = 0;
bool cacheWritesFail = false;

void WaitForDisk()
{
    if (diskDelay.count() == 0)
        return;
    diskOperationCount++;
    isDiskBusy = true;
    std::this_thread::sleep_for(diskDelay);
    isDiskBusy = false;
}

// The rig's console and cache files behind the slow disk.
struct SlowConsole final : public keys::ConsoleAccess {
    [[nodiscard]] keys::ConsoleIdentity ReadIdentity() override
    {
        return console->ReadIdentity();
    }

    [[nodiscard]] keys::TitleIdentity ReadTitleIdentity() override
    {
        return console->ReadTitleIdentity();
    }

    [[nodiscard]] bool ReadSector(uint32_t sectorIndex, std::span<std::byte, keys::SECTOR_BYTES> sector) override
    {
        WaitForDisk();
        return console->ReadSector(sectorIndex, sector);
    }

    [[nodiscard]] bool WriteSector(uint32_t sectorIndex, std::span<const std::byte, keys::SECTOR_BYTES> sector) override
    {
        WaitForDisk();
        return console->WriteSector(sectorIndex, sector);
    }

    keys::ConsoleAccess *console = nullptr;
};

struct SlowStorage final : public ticket_cache::CacheStorage {
    [[nodiscard]] bool ReadCacheFile(ticket_cache::CacheKind kind, std::span<std::byte> file) override
    {
        WaitForDisk();
        cacheReadCounts[static_cast<size_t>(kind)]++;
        lockedCacheCallCount += lockDepth > 0 ? 1 : 0;
        return storage->ReadCacheFile(kind, file);
    }

    [[nodiscard]] bool WriteCacheFile(ticket_cache::CacheKind kind, std::span<const std::byte> file) override
    {
        WaitForDisk();
        cacheWriteCounts[static_cast<size_t>(kind)]++;
        lockedCacheCallCount += lockDepth > 0 ? 1 : 0;
        return !cacheWritesFail && storage->WriteCacheFile(kind, file);
    }

    [[nodiscard]] bool DeleteCacheFile(ticket_cache::CacheKind kind) override
    {
        WaitForDisk();
        return storage->DeleteCacheFile(kind);
    }

    ticket_cache::CacheStorage *storage = nullptr;
};

SlowConsole slowConsole;
SlowStorage slowStorage;

// The network stack behind the live area's interface for secure addresses: it notes the IP packets it is handed and
// the addresses whose connections it is told to reset.
struct NotingStack final : public sessions::SocketStack {
    void DeliverPacket(std::span<const std::byte> ipPacket) override
    {
        packets.emplace_back(ipPacket.begin(), ipPacket.end());
    }

    void ResetConnections(const sessions::SecureAddress &remote) override
    {
        resets.push_back(remote);
    }

    std::vector<Bytes> packets;
    std::vector<sessions::SecureAddress> resets;
};

// The console's datagrams on their way to the simulated network. While it holds them, a datagram goes into a buffer
// of its own instead and nothing is allocated: for the checks that count the heap allocations of a frame that sends.
struct Wire final : public logon::Transport {
    explicit Wire(simulated::MemoryNetwork *network) : network(network) {}

    [[nodiscard]] bool IsNetworkReady() override
    {
        return network->IsNetworkReady();
    }

    [[nodiscard]] logon::IPv4Address GetLocalAddress() override
    {
        return network->GetLocalAddress();
    }

    [[nodiscard]] std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> GetEthernetAddress() override
    {
        return network->GetEthernetAddress();
    }

    [[nodiscard]] bool Send(uint16_t localPort, const logon::Endpoint &remote, std::span<const std::byte> datagram) override
    {
        if (lockDepth == 0)
            unlockedSendCount++;
        if (!holds)
            return network->Send(localPort, remote, datagram);
        std::copy(datagram.begin(), datagram.end(), held.begin());
        heldCount++;
        heldForWatched += remote == watched ? 1 : 0;
        return true;
    }

    [[nodiscard]] bool Receive(uint16_t localPort, std::span<std::byte> buffer, size_t *size, logon::Endpoint *from) override
    {
        return network->Receive(localPort, buffer, size, from);
    }

    simulated::MemoryNetwork *network;
    bool holds = false;
    std::array<std::byte, gateway::MAXIMUM_PACKET_BYTES> held{};
    int heldCount = 0;
    logon::Endpoint watched;  // of the held datagrams, the ones for this endpoint are counted by themselves
    int heldForWatched = 0;
};

const char *DescribeState(SignInState state)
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

void CheckResult(const std::string &name, live::Result got, live::Result wanted)
{
    Check(name, live::DescribeResult(got), live::DescribeResult(wanted));
}

void CheckState(const std::string &name, SignInState got, SignInState wanted)
{
    Check(name, DescribeState(got), DescribeState(wanted));
}

// Takes every waiting event; returns their kinds and results as text, oldest first: "0:success 1:the connection was lost".
std::string TakeEvents()
{
    std::string list;
    live::Event event;
    while (live::NextEvent(&event)) {
        if (!list.empty())
            list += " ";
        list += std::to_string(static_cast<int>(event.kind)) + ":" + live::DescribeResult(event.result);
    }
    return list;
}

// The pass code of the rig's third account and the inputs that make it.
constexpr std::array<live::PasscodeInput, live::PASSCODE_INPUTS> PASSCODE = {live::PasscodeInput::DPAD_UP, live::PasscodeInput::X,
                                                                              live::PasscodeInput::LEFT_TRIGGER, live::PasscodeInput::RIGHT_TRIGGER};
constexpr uint32_t STORED_PASSCODE = 0x0A090501;
// The same four inputs as bytes, the first first.
constexpr std::byte PASSCODE_BYTES[] = {std::byte{0x01}, std::byte{0x05}, std::byte{0x09}, std::byte{0x0A}};

// The suite's signed-in console with three accounts on its hard disk (the suite's two and one with a pass code, in
// the disk's slots 0, 2 and 5) and the presence service behind its gateway. While a rig lives, the live area runs on
// it; it shuts the live area down when it goes.
struct Rig : SignedInConsole {
    Rig()
    {
        locked.userOptions = keys::OPTION_PASSCODE_REQUIRED;
        locked.passcode = STORED_PASSCODE;
        world.servers.principals[ClientNameOf(locked)] = simulated::Principal{locked.key, locked.gamertag.data()};
        StoreUser(0, first);
        StoreUser(2, second);
        StoreUser(5, locked);
        server.answer = [this](const simulated::SeenCall &request) {
            if (request.requestLine.find("/xstats/") != std::string::npos)
                return boards.Answer(request);
            if (request.requestLine.find("/xmessaging.srf") != std::string::npos)
                return inboxes.Answer(request);
            return request.requestLine.find("/xmatch/") != std::string::npos ? matches.Answer(request) : service.Answer(request);
        };
        boards.names[first.userId] = "Player One";
        boards.names[second.userId] = "Second";
        world.gateway.forward = [this](std::span<const std::byte> body) {
            if (other != nullptr)
                other->HandleForwardedMessage(body);
        };
        service.users[first.userId] = simulated::ServiceUser{};
        service.users[second.userId] = simulated::ServiceUser{};
        service.users[locked.userId] = simulated::ServiceUser{};
        networkStarts = true;
        stackStarts = true;
        cacheWritesFail = false;
        cacheReadCounts = {};
        cacheWriteCounts = {};
        logLines.clear();
        static_cast<void>(TakeEvents());
        activeRig = this;
    }

    ~Rig()
    {
        live::Shutdown();
        live::SetLogLevel(live::LogLevel::NONE);
        activeRig = nullptr;
    }

    // Writes an account into a slot of the hard disk and the slot into the index.
    void StoreUser(uint32_t slot, const keys::AccountRecord &account)
    {
        const keys::ConsoleKey &hardDiskKey = world.console.identity.hardDiskKey;
        index[slot] = keys::UserSlot{.inUse = 1, .vector = MakeArray<keys::CIPHER_VECTOR_BYTES>(static_cast<uint8_t>(0x10 * (slot + 1)))};
        keys::SectorPayload payload{};
        if (keys::WriteAccountRecord(account, keys::ProtectUserAccount(hardDiskKey, index[slot].vector),
                                     std::span(payload).first<keys::ACCOUNT_RECORD_BYTES>()) != keys::Result::SUCCESS)
            failures++;
        keys::BuildSector(payload, world.console.sectors[keys::FIRST_USER_SECTOR + slot]);
        payload = keys::SectorPayload{};
        keys::WriteUserIndex(index, &payload);
        keys::BuildSector(payload, world.console.sectors[keys::USER_INDEX_SECTOR]);
    }

    // The console as other consoles reach it.
    [[nodiscard]] logon::Endpoint GetPublicEndpoint() const
    {
        return logon::Endpoint{world.gateway.consolePublicAddress, world.gateway.consolePublicPort};
    }

    // Puts a second console on the network, in a session.
    void AddOtherConsole(const live::SessionId &session, const live::SessionKey &key)
    {
        logon::Endpoint endpoint = {{std::byte{198}, std::byte{51}, std::byte{100}, std::byte{77}}, 3074};
        other = std::make_unique<simulated::SimulatedConsole>(
            logon::IPv4Address{std::byte{10}, std::byte{1}, std::byte{1}, std::byte{77}}, endpoint,
            std::array<std::byte, 6>{std::byte{0x00}, std::byte{0x50}, std::byte{0xF2}, std::byte{0x00}, std::byte{0x00}, std::byte{0x77}}, 0x70);
        other->SetSession(std::as_bytes(std::span(session.bytes)), std::as_bytes(std::span(key.bytes)));
    }

    // Carries what the console sent to the other console, and what that one sent back; what the console sent to its
    // service stays for the service.
    void CarryDatagrams()
    {
        if (other == nullptr)
            return;
        std::vector<simulated::Datagram> kept;
        for (const simulated::Datagram &datagram : world.network.sent) {
            if (datagram.localPort != gateway::GATEWAY_PORT || datagram.remote != other->publicEndpoint) {
                kept.push_back(datagram);
                continue;
            }
            if (!isCut)
                other->HandleDatagram(datagram.bytes, GetPublicEndpoint());
        }
        world.network.sent = kept;
        std::vector<simulated::Outgoing> outbox;
        outbox.swap(other->outbox);
        for (const simulated::Outgoing &outgoing : outbox) {
            if (!isCut && outgoing.to == GetPublicEndpoint())
                world.network.Deliver(gateway::GATEWAY_PORT, other->publicEndpoint, outgoing.bytes);
        }
    }

    // One frame of a title: the live area takes its step, the datagrams travel, the service answers, the time moves
    // on.
    SignInState Frame()
    {
        SignInState state = live::Update();
        CarryDatagrams();
        world.RunService();
        world.Advance(FRAME);
        return state;
    }

    void Run(Milliseconds duration)
    {
        for (Milliseconds elapsed{0}; elapsed < duration; elapsed += FRAME)
            static_cast<void>(Frame());
    }

    // Runs frames until the sign-in is no longer under way, two minutes at most; returns its state.
    SignInState Settle()
    {
        for (int frame = 0; frame < 1200 && live::GetSignInState() == SignInState::SIGNING_IN; frame++)
            static_cast<void>(Frame());
        return live::GetSignInState();
    }

    // Starts a sign-in. The simulated ticket servers name their second gateway in every service ticket after the
    // first, as a service does for the services it grants at a second asking: each sign-in here is a first asking.
    live::Result Start(const live::SignInOptions &options)
    {
        world.servers.ticketGrantingRequests = 0;
        return live::StartSignIn(options);
    }

    // Starts a sign-in of the first account on port 0 and runs it until it settles.
    SignInState SignInFirst()
    {
        live::SignInOptions options;
        options.players[0].user = first.userId;
        if (Start(options) != live::Result::SUCCESS)
            return live::GetSignInState();
        return Settle();
    }

    simulated::PresenceService service;
    simulated::MatchService matches;
    simulated::StatisticsService boards;
    simulated::MessageService inboxes;
    Wire wire{&world.network};
    NotingStack stack;
    std::unique_ptr<sessions::SocketInterface> sockets;  // made and freed by the live area's services
    std::unique_ptr<simulated::SimulatedConsole> other;
    bool isCut = false;  // nothing travels between the two consoles
    keys::AccountRecord locked = MakeAccount(0x0009000000000ABC, "Locked", "PASSPORT.NET", 0x60);
    keys::UserIndex index{};
};

// A console address as a title holds it.
live::ConsoleAddress CopyAddress(const std::array<std::byte, 36> &address)
{
    live::ConsoleAddress copy{};
    std::memcpy(copy.bytes.data(), address.data(), copy.bytes.size());
    return copy;
}

std::string FormatUserId(uint64_t userId)
{
    char text[20];
    std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(userId));
    return text;
}

// The users' states the gateway got in pulses from its packet firstPacket on, each as the user's id and the fields
// that travelled: "id state=0x00000001 session=... data=...".
std::vector<std::string> ListStates(const simulated::Gateway &gateway, size_t firstPacket)
{
    std::vector<std::string> states;
    for (size_t index = firstPacket; index < gateway.packets.size(); index++) {
        const simulated::SeenPacket &packet = gateway.packets[index];
        if (packet.transport != gateway::Transport::INTERNAL || packet.messageType != gateway::MESSAGE_PRESENCE_PULSE)
            continue;
        gateway::PresencePulseReader reader(std::span(packet.data).subspan(gateway::MESSAGE_HEADER_BYTES));
        uint32_t acknowledged = 0;
        if (!reader.ReadAcknowledgement(&acknowledged))
            continue;
        gateway::PresenceUpdate update;
        while (reader.ReadNext(&update) == gateway::ReadStep::ITEM) {
            std::string state = FormatUserId(update.userId);
            if ((update.changeBits & gateway::PRESENCE_CHANGE_STATE) != 0)
                state += " state=" + Hex(update.stateFlags);
            if ((update.changeBits & gateway::PRESENCE_CHANGE_SESSION) != 0)
                state += " session=" + Dump(update.sessionId);
            if ((update.changeBits & gateway::PRESENCE_CHANGE_TITLE_DATA) != 0)
                state += " data=" + Text(update.titleData);
            states.push_back(state);
        }
    }
    return states;
}

bool Contains(const std::vector<std::string> &list, const std::string &wanted)
{
    return std::find(list.begin(), list.end(), wanted) != list.end();
}

size_t CountDeletes(const simulated::Gateway &gateway)
{
    return static_cast<size_t>(std::count_if(gateway.packets.begin(), gateway.packets.end(), [](const simulated::SeenPacket &packet) {
        return packet.transport == gateway::Transport::INTERNAL && packet.messageType == gateway::MESSAGE_DELETE;
    }));
}

// --- Results

// Every result and every NAT type has a description of its own.
void TestDescriptions()
{
    std::vector<std::string> names;
    bool distinct = true;
    for (int value = 0; value <= static_cast<int>(live::Result::CLOCK_SKEW); value++) {
        std::string name = live::DescribeResult(static_cast<live::Result>(value));
        distinct = distinct && !name.empty() && name != "unknown" && !Contains(names, name);
        names.push_back(name);
    }
    Check("every result has a description of its own", distinct && names.size() == 37);
    Check("a value that is no result", live::DescribeResult(static_cast<live::Result>(200)), "unknown");
    Check("the results a title's screens show", std::string(live::DescribeResult(live::Result::NO_NETWORK)) + "/" +
                                                    live::DescribeResult(live::Result::WRONG_PASSCODE) + "/" +
                                                    live::DescribeResult(live::Result::SIGNED_IN_ELSEWHERE),
          "no network connection/wrong pass code/the account signed in on another console");
    Check("the NAT types", std::string(live::DescribeNATType(live::NATType::UNKNOWN)) + "/" + live::DescribeNATType(live::NATType::OPEN) + "/" +
                               live::DescribeNATType(live::NATType::MODERATE) + "/" + live::DescribeNATType(live::NATType::STRICT),
          "unknown/open/moderate/strict");
}

// What a failed sign-in says, as text: its state, its result, the events it left.
std::string DescribeEnd()
{
    return std::string(DescribeState(live::GetSignInState())) + ", " + live::DescribeResult(live::GetSignInResult()) + ", events " + TakeEvents();
}

std::string WantedEnd(live::Result result)
{
    return std::string("failed, ") + live::DescribeResult(result) + ", events 1:" + live::DescribeResult(result);
}

// A sign-in that cannot start says why at once, and one the service ends on its way says why in its result and its
// event, for each cause a service or a network can bring about.
void TestFailedSignIns()
{
    {
        Rig rig;
        networkStarts = false;
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        CheckResult("a network that does not start", rig.Start(options), live::Result::NO_NETWORK);
        CheckState("leaves the title signed out", live::GetSignInState(), SignInState::SIGNED_OUT);
        networkStarts = true;
        rig.world.network.ready = false;
        CheckResult("a network without a cable or an address", rig.Start(options), live::Result::NO_NETWORK);
        Check("leaves no event", TakeEvents(), "");
    }
    {
        Rig rig;
        stackStarts = false;
        int closed = closeCount;
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        CheckResult("a network stack that does not take Live's interface", rig.Start(options), live::Result::FAILED);
        Check("leaves the title signed out, what was opened closed again, and no event",
              live::GetSignInState() == SignInState::SIGNED_OUT && closeCount == closed + 1 && TakeEvents().empty());
        CheckResult("and the sessions without their state", live::RegisterSessionKey(live::SessionId{{0x8A}}, live::SessionKey{}),
                    live::Result::NOT_SIGNED_IN);
        stackStarts = true;
        CheckResult("the next sign-in starts", rig.Start(options), live::Result::SUCCESS);
        CheckState("and signs the user in", rig.Settle(), SignInState::SIGNED_IN);
    }
    {
        Rig rig;
        rig.world.resolver.names.clear();
        static_cast<void>(rig.SignInFirst());
        Check("servers whose names have no address", DescribeEnd(), WantedEnd(live::Result::SERVICE_UNREACHABLE));
        Check("the code behind it", Hex(live::GetDiagnostics().serviceCode), "0x80151001");
    }
    {
        Rig rig;
        rig.world.servers.silent = true;
        static_cast<void>(rig.SignInFirst());
        Check("ticket servers that do not answer", DescribeEnd(), WantedEnd(live::Result::SERVICE_UNREACHABLE));
        Check("the datagrams that got no answer", live::GetDiagnostics().ticketDatagramsSent >= logon::REQUEST_ATTEMPTS);
    }
    {
        Rig rig;
        rig.world.servers.principals.erase("Player_One@xbox.com");
        static_cast<void>(rig.SignInFirst());
        Check("a user the service does not know", DescribeEnd(), WantedEnd(live::Result::USER_REFUSED));
        Check("the ticket server's error", live::GetDiagnostics().ticketServerError, 6);
    }
    const struct {
        uint32_t code;
        live::Result result;
        const char *name;
    } REFUSALS[] = {
        {0x80151001, live::Result::SERVICE_UNREACHABLE, "a service that says it cannot be reached"},
        {0x80151002, live::Result::UPDATE_REQUIRED, "a service that refuses the title's version"},
        {0x80151003, live::Result::SERVERS_BUSY, "a service that is busy"},
        {0x80151006, live::Result::USER_REFUSED, "a service that refuses the users"},
        {0x80151234, live::Result::SERVICE_FAILED, "a service that refuses the sign-in with a code of its own"},
    };
    for (const auto &refusal : REFUSALS) {
        Rig rig;
        rig.world.servers.overallResult = refusal.code;
        static_cast<void>(rig.SignInFirst());
        Check(refusal.name, DescribeEnd(), WantedEnd(refusal.result));
        if (refusal.result == live::Result::SERVICE_FAILED) {
            Check("its code is kept", Hex(live::GetServiceCode()), Hex(refusal.code));
            Check("and the C API gives the same", xodk_live_get_service_code() == live::GetServiceCode());
        }
    }
    {
        Rig rig;
        rig.world.gateway.silent = true;
        static_cast<void>(rig.SignInFirst());
        Check("a gateway that does not answer", DescribeEnd(), WantedEnd(live::Result::SERVICE_UNREACHABLE));
        Check("the datagrams it got", live::GetDiagnostics().gatewayDatagramsSent > 0);
    }
    {
        Rig rig;
        rig.world.servers.serviceRules[logon::SERVICE_PRESENCE] = simulated::ServiceRule{.result = 0x80151101};
        static_cast<void>(rig.SignInFirst());
        Check("a sign-in without the presence service", DescribeEnd(), WantedEnd(live::Result::SERVICE_NOT_GRANTED));
    }
    {
        Rig rig;
        rig.server.silent = true;
        static_cast<void>(rig.SignInFirst());
        Check("a presence service that does not answer", DescribeEnd(), WantedEnd(live::Result::SERVICE_UNREACHABLE));
        Check("the gateway is told that the console leaves", CountDeletes(rig.world.gateway), 1);
    }
    const struct {
        const char *header;
        live::Result result;
        const char *name;
    } ALIVE_FAILURES[] = {
        {"X-Err: 80152001", live::Result::SERVERS_BUSY, "a presence service that is busy"},
        {"X-Err: 80152005", live::Result::CONNECTION_LOST, "a presence service that refuses the tickets"},
        {"X-Err: 80151006", live::Result::USER_REFUSED, "a presence service that refuses the users"},
        {"X-Err: 80150123", live::Result::SERVICE_FAILED, "a presence service that fails with a code of its own"},
    };
    for (const auto &failure : ALIVE_FAILURES) {
        Rig rig;
        rig.service.extraHeaders = {failure.header};
        static_cast<void>(rig.SignInFirst());
        Check(failure.name, DescribeEnd(), WantedEnd(failure.result));
        if (failure.result == live::Result::SERVICE_FAILED)
            Check("its code is kept", Hex(live::GetServiceCode()), "0x80150123");
    }
    {
        Rig rig;
        rig.service.users.erase(rig.first.userId);
        static_cast<void>(rig.SignInFirst());
        Check("a presence service that does not know the user", DescribeEnd(), WantedEnd(live::Result::USER_REFUSED));
    }
    {
        Rig rig;
        rig.service.alterBody = [](Bytes *body) {
            body->resize(10);
        };
        static_cast<void>(rig.SignInFirst());
        Check("a presence service whose reply is malformed", DescribeEnd(), WantedEnd(live::Result::FAILED));
    }
    {
        // The service sets a delay between two alive requests under which a request inside it fails.
        Rig rig;
        rig.service.extraHeaders = {"X-Delay: 60000", "X-DelayFlags: 22"};
        CheckState("a sign-in whose reply sets a delay", rig.SignInFirst(), SignInState::SIGNED_IN);
        live::SignOut();
        static_cast<void>(TakeEvents());
        static_cast<void>(rig.SignInFirst());
        Check("a second sign-in inside the service's delay", DescribeEnd(), WantedEnd(live::Result::THROTTLED));
    }
}

// A signed-in title learns that the service dropped the console, why, and that its users are gone.
void TestLostConnection()
{
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        static_cast<void>(TakeEvents());
        rig.world.gateway.SendDelete(gateway::DELETE_REASON_DUPLICATE_LOGON);
        rig.Run(Milliseconds(300));
        Check("the account signs in on another console", DescribeEnd(), WantedEnd(live::Result::SIGNED_IN_ELSEWHERE));
        Check("the users are gone", live::GetUser(0).id, 0);
        Check("the NAT type is unknown", live::DescribeNATType(live::GetNATType()), "unknown");
        live::SignOut();
        Check("a sign-out after the end leaves no second event", DescribeState(live::GetSignInState()) + std::string(", events ") + TakeEvents(),
              "signed out, events ");
    }
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        static_cast<void>(TakeEvents());
        rig.world.gateway.SendDelete(gateway::DELETE_REASON_CLOSED);
        rig.Run(Milliseconds(300));
        Check("the gateway drops the console", DescribeEnd(), WantedEnd(live::Result::CONNECTION_LOST));
    }
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        static_cast<void>(TakeEvents());
        rig.world.gateway.silent = true;
        rig.Run(Milliseconds(14000));
        CheckState("a gateway silent for less than its time-out", live::GetSignInState(), SignInState::SIGNED_IN);
        rig.Run(Milliseconds(8000));
        Check("a gateway that falls silent", DescribeEnd(), WantedEnd(live::Result::CONNECTION_LOST));
    }
}

// --- The sign-in

// The course of a sign-in as a title sees it: nothing before the first call, signing in, signed in with its user, the
// services, the connection, the sign-out, a second sign-in from the cached tickets, one started over another, the
// shutdown.
void TestSignIn()
{
    Rig rig;
    World &world = rig.world;
    world.servers.bandwidth = 0x0001F405;
    int opened = openCount;
    int closed = closeCount;
    CheckState("before the first sign-in an update says signed out", live::Update(), SignInState::SIGNED_OUT);
    CheckResult("with a result of success", live::GetSignInResult(), live::Result::SUCCESS);
    Check("no user, no NAT type, no service, no event",
          live::GetUser(0).id == 0 && live::GetNATType() == live::NATType::UNKNOWN &&
              live::GetServiceStatus(live::Service::MATCHMAKING) == live::Result::NOT_SIGNED_IN && TakeEvents().empty());
    live::UserState idle;
    CheckResult("a user's state before the sign-in", live::SetUserState(0, idle), live::Result::NOT_SIGNED_IN);
    live::SignOut();
    live::Shutdown();
    Check("signing out and shutting down before the first sign-in does nothing", openCount == opened && closeCount == closed && TakeEvents().empty());

    live::SignInOptions options;
    options.players[0].user = rig.first.userId;
    options.statistics = true;
    CheckResult("the sign-in starts", rig.Start(options), live::Result::SUCCESS);
    Check("the network and the services were opened once", openCount - opened, 1);
    CheckState("its state", live::GetSignInState(), SignInState::SIGNING_IN);
    CheckResult("its result", live::GetSignInResult(), live::Result::RUNNING);
    Check("while signing in: no user, no NAT type, no event", live::GetUser(0).id == 0 && live::GetNATType() == live::NATType::UNKNOWN && TakeEvents().empty());
    Milliseconds start = world.now;
    CheckState("the user is signed in", rig.Settle(), SignInState::SIGNED_IN);
    Check("within a few seconds", world.now - start < Milliseconds(5000));
    CheckResult("its result", live::GetSignInResult(), live::Result::SUCCESS);
    Check("one event: signed in", TakeEvents(), "0:success");

    live::SignedInUser user = live::GetUser(0);
    Check("the user of port 0", FormatUserId(user.id) + " " + user.gamertag.data(), FormatUserId(rig.first.userId) + " Player One");
    Check("who is no guest and has every right",
          user.guestNumber == 0 && user.mayUseVoice && user.mayPurchase && !user.hasMessage && !user.needsAccountManagement);
    Check("the other ports are empty", live::GetUser(1).id == 0 && live::GetUser(2).id == 0 && live::GetUser(3).id == 0);
    Check("a port that does not exist is empty", live::GetUser(-1).id == 0 && live::GetUser(4).id == 0);
    CheckResult("the matchmaking service", live::GetServiceStatus(live::Service::MATCHMAKING), live::Result::SUCCESS);
    CheckResult("the statistics service", live::GetServiceStatus(live::Service::STATISTICS), live::Result::SUCCESS);
    Check("the NAT type", live::DescribeNATType(live::GetNATType()), "open");
    live::ConnectionInfo connection = live::GetConnectionInfo();
    Check("the console as the service sees it", network::Ipv4Address{{203, 0, 113, 9}} == connection.publicAddress && connection.publicPort == 40123);
    Check("the service's limit on what the console sends", connection.upstreamLimitBitsPerSecond, 0x0001F400);

    // What the service saw.
    const simulated::SeenRequest &ticketRequest = world.servers.seen.back();
    Check("the sign-in names the title and its version", ticketRequest.versionValid && ticketRequest.services.titleId == TITLE_ID &&
                                                             ticketRequest.services.titleVersion == 3);
    Check("and the regions of its certificate", ticketRequest.services.gameRegion == world.console.title.gameRegion);
    Check("the presence service was told about the user", rig.service.seen.size() == 1 && rig.service.seen[0].userId == rig.first.userId &&
                                                              rig.service.seen[0].titleId == TITLE_ID);
    Check("with one alive request, before any pulse carried a state", rig.service.requestCount == 1 && ListStates(world.gateway, 0).empty());
    rig.Run(Milliseconds(6000));
    Check("the user is published as online",
          Contains(ListStates(world.gateway, 0), FormatUserId(rig.first.userId) + " state=" + Hex(presence::MakeStateFlags(presence::STATE_ONLINE, 0))));

    // A user's state.
    size_t seen = world.gateway.packets.size();
    live::UserState playing;
    playing.playing = true;
    playing.joinable = true;
    playing.voice = true;
    playing.session.bytes = {0x81, 2, 3, 4, 5, 6, 7, 8};
    Bytes data = ToBytes("canyon");
    playing.data = data;
    CheckResult("the user's state is set", live::SetUserState(0, playing), live::Result::SUCCESS);
    rig.Run(Milliseconds(6000));
    uint32_t playingFlags = presence::STATE_ONLINE | presence::STATE_PLAYING | presence::STATE_JOINABLE | presence::STATE_VOICE;
    Check("it reaches the gateway with a pulse",
          Contains(ListStates(world.gateway, seen),
                   FormatUserId(rig.first.userId) + " state=" + Hex(presence::MakeStateFlags(playingFlags, 0)) + " session=8102030405060708 data=canyon"));
    Bytes tooMuch(live::MAX_STATE_DATA_BYTES + 1);
    playing.data = tooMuch;
    CheckResult("too much state data", live::SetUserState(0, playing), live::Result::INVALID_ARGUMENT);
    CheckResult("the state of a port that does not exist", live::SetUserState(4, idle), live::Result::INVALID_ARGUMENT);
    CheckResult("the state of an empty port", live::SetUserState(1, idle), live::Result::NOT_SIGNED_IN);
    CheckState("the sign-in stands", live::GetSignInState(), SignInState::SIGNED_IN);
    Check("and left no further event", TakeEvents(), "");

    live::Diagnostics diagnostics = live::GetDiagnostics();
    Check("the counters of a sign-in", diagnostics.ticketDatagramsSent > 0 && diagnostics.gatewayDatagramsSent > diagnostics.packetsSent &&
                                           diagnostics.packetsSent > 0 && diagnostics.pulseRepliesReceived > 0 && diagnostics.pulseRepliesDropped == 0 &&
                                           diagnostics.gatewayResponsesDropped == 0);
    Check("the code of an established sign-in", Hex(diagnostics.serviceCode), "0x001510F0");
    Check("the longest hold of the lock in the sign-in, and no wait of a network thread the suite does not have",
          diagnostics.longestLockHoldMicroseconds > 0 && diagnostics.longestNetworkWaitMicroseconds == 0);

    // The sign-out.
    live::SignOut();
    CheckState("after the sign-out", live::GetSignInState(), SignInState::SIGNED_OUT);
    CheckResult("its result", live::GetSignInResult(), live::Result::SUCCESS);
    Check("one event: the sign-in ended in success", TakeEvents(), "1:success");
    world.RunService();
    Check("the gateway was told", CountDeletes(world.gateway), 1);
    Check("the user is gone", live::GetUser(0).id == 0 && live::GetNATType() == live::NATType::UNKNOWN && live::GetConnectionInfo().publicPort == 0);
    CheckState("an update says signed out", rig.Frame(), SignInState::SIGNED_OUT);

    // Again: the tickets come from the cache.
    CheckResult("a second sign-in starts", rig.Start(options), live::Result::SUCCESS);
    CheckState("and signs the user in", rig.Settle(), SignInState::SIGNED_IN);
    Check("with the cached tickets", live::GetDiagnostics().ticketDatagramsSent, 0);
    Check("the counters are the second sign-in's own", live::GetDiagnostics().pulseRepliesReceived < diagnostics.pulseRepliesReceived);
    Check("the services were not opened again", openCount - opened, 1);
    static_cast<void>(TakeEvents());

    // A sign-in over one that stands.
    options.players[0].user = rig.second.userId;
    options.statistics = false;
    size_t deletes = CountDeletes(world.gateway);
    CheckResult("a sign-in of another user over the one that stands", rig.Start(options), live::Result::SUCCESS);
    world.RunService();
    Check("signs the first out", CountDeletes(world.gateway) - deletes, 1);
    CheckState("and signs the other in", rig.Settle(), SignInState::SIGNED_IN);
    Check("the user of port 0", std::string(live::GetUser(0).gamertag.data()), "Second");
    Check("the events in their order", TakeEvents(), "1:success 0:success");
    CheckResult("a service the sign-in did not ask for", live::GetServiceStatus(live::Service::STATISTICS), live::Result::SERVICE_NOT_GRANTED);

    live::Shutdown();
    CheckState("after the shutdown", live::Update(), SignInState::SIGNED_OUT);
    Check("the services were closed", closeCount - closed, 1);
    Check("the shutdown's event", TakeEvents(), "1:success");
    CheckResult("a sign-in after the shutdown starts", rig.Start(options), live::Result::SUCCESS);
    Check("and opens the services again", openCount - opened, 2);
    CheckState("and signs the user in", rig.Settle(), SignInState::SIGNED_IN);
}

// A service the sign-in asked for and did not get says why.
void TestServiceStatus()
{
    Rig rig;
    rig.world.servers.serviceRules[logon::SERVICE_MATCHMAKING] = simulated::ServiceRule{.result = 0x80151101};
    rig.world.servers.serviceRules[logon::SERVICE_STATISTICS] = simulated::ServiceRule{.omitted = true};
    live::SignInOptions options;
    options.players[0].user = rig.first.userId;
    options.statistics = true;
    CheckResult("a sign-in that asks for both services", rig.Start(options), live::Result::SUCCESS);
    CheckState("stands without them", rig.Settle(), SignInState::SIGNED_IN);
    CheckResult("a service the service refuses", live::GetServiceStatus(live::Service::MATCHMAKING), live::Result::SERVICE_NOT_GRANTED);
    CheckResult("a service the reply has no answer for", live::GetServiceStatus(live::Service::STATISTICS), live::Result::SERVICE_UNREACHABLE);
    CheckResult("the presence service comes with the sign-in", live::GetServiceStatus(live::Service::PRESENCE), live::Result::SUCCESS);
    live::SignOut();
    CheckResult("no service without a sign-in", live::GetServiceStatus(live::Service::PRESENCE), live::Result::NOT_SIGNED_IN);
}

// What the service says about each user reaches the title: a waiting message, an account that needs management, the
// rights the service takes away.
void TestUserResults()
{
    {
        Rig rig;
        // The users are in the tickets in ascending order of their ids: the first account, then the second.
        rig.world.servers.userFlags = {0x00010000, 0x00020000, 0, 0};
        rig.world.servers.userResults = {0, 0x001512F0, 0, 0};
        live::SignInOptions options;
        options.players[0].user = rig.second.userId;
        options.players[1].user = rig.first.userId;
        CheckResult("two users sign in", rig.Start(options), live::Result::SUCCESS);
        CheckState("and are signed in", rig.Settle(), SignInState::SIGNED_IN);
        live::SignedInUser second = live::GetUser(0);
        live::SignedInUser first = live::GetUser(1);
        Check("a user with a message who may not purchase", second.id == rig.second.userId && second.hasMessage && !second.mayPurchase && second.mayUseVoice);
        Check("a user who may not use voice", first.id == rig.first.userId && !first.hasMessage && first.mayPurchase && !first.mayUseVoice);
        Check("both were named to the presence service", rig.service.seen.size(), 2);
    }
    {
        Rig rig;
        rig.service.users[rig.first.userId].code = presence::CODE_USER_REQUIRES_MANAGEMENT;
        rig.service.users[rig.second.userId].code = presence::CODE_USER_HAS_MESSAGE;
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        options.players[2].user = rig.second.userId;
        CheckResult("two users sign in", rig.Start(options), live::Result::SUCCESS);
        CheckState("and the sign-in stands", rig.Settle(), SignInState::SIGNED_IN);
        live::SignedInUser managed = live::GetUser(0);
        Check("a user whose account needs management is signed in", managed.id == rig.first.userId && managed.needsAccountManagement);
        Check("with the presence service's code", Hex(managed.serviceCode), "0x80151200");
        Check("a user the presence service has a message for", live::GetUser(2).hasMessage && !live::GetUser(2).needsAccountManagement);
        Check("with that code", Hex(live::GetUser(2).serviceCode), "0x001512F0");
        live::UserState idle;
        CheckResult("the state of the user whose account needs management", live::SetUserState(0, idle), live::Result::SUCCESS);
        CheckResult("the state of the other", live::SetUserState(2, idle), live::Result::SUCCESS);
        rig.Run(Milliseconds(6000));
        bool publishedFirst = false;
        for (const std::string &state : ListStates(rig.world.gateway, 0))
            publishedFirst = publishedFirst || state.starts_with(FormatUserId(rig.first.userId));
        Check("the user whose account needs management is published as online", publishedFirst);
    }
    {
        // A failure code for a user in the sign-in's own reply: the sign-in goes on and the user is signed in with it.
        Rig rig;
        rig.world.servers.userResults = {0x80151234, 0, 0, 0};
        rig.service.users[rig.first.userId].code = presence::CODE_USER_HAS_MESSAGE;
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        options.players[1].user = rig.second.userId;
        CheckResult("a user the service flags and another sign in", rig.Start(options), live::Result::SUCCESS);
        CheckState("and the sign-in stands", rig.Settle(), SignInState::SIGNED_IN);
        live::SignedInUser flagged = live::GetUser(0);
        Check("the flagged user is signed in and needs account management", flagged.id == rig.first.userId && flagged.needsAccountManagement);
        Check("the sign-in's code for the user stays, whatever the presence service says", Hex(flagged.serviceCode), "0x80151234");
        Check("the other user is not flagged", !live::GetUser(1).needsAccountManagement && live::GetUser(1).serviceCode == 0);
        Check("both were named to the presence service", rig.service.seen.size(), 2);
        live::UserState playing;
        playing.playing = true;
        CheckResult("the flagged user's state can be set", live::SetUserState(0, playing), live::Result::SUCCESS);
        rig.Run(Milliseconds(6000));
        bool publishedFlagged = false;
        for (const std::string &state : ListStates(rig.world.gateway, 0))
            publishedFlagged = publishedFlagged || state.starts_with(FormatUserId(rig.first.userId));
        Check("and the flagged user is published", publishedFlagged);
    }
}

// The title is signed in once the console's NAT type is decided: with a NAT detection service behind a second gateway
// the sign-in waits for the decision, inside its 90 seconds, and the type a title reads when it is signed in is the
// decided one.
void TestNATDecision()
{
    {
        // The second gateway sees the console at the same port and no port-filter test is answered: moderate.
        Rig rig;
        rig.world.servers.serviceRules[logon::SERVICE_NAT_DETECTION] = simulated::ServiceRule{.port = 4020, .askAgainFirst = true};
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        CheckResult("a sign-in behind a NAT the service tests", rig.Start(options), live::Result::SUCCESS);
        Milliseconds started = rig.world.now;
        while (rig.service.seen.empty() && rig.world.now - started < Milliseconds(30000))
            static_cast<void>(rig.Frame());
        rig.Run(Milliseconds(1000));
        Check("the presence service has taken the user", rig.service.seen.size(), 1);
        CheckState("the title is not signed in while the NAT type is tested", live::GetSignInState(), SignInState::SIGNING_IN);
        Check("and reads no NAT type", live::DescribeNATType(live::GetNATType()), "unknown");
        CheckState("the sign-in completes", rig.Settle(), SignInState::SIGNED_IN);
        Check("with the decided NAT type", live::DescribeNATType(live::GetNATType()), "moderate");
        Check("after the four tests", rig.world.secondGateway.portFilterTests, 4);
        Check("some eight seconds after the first", (rig.world.now - started).count() > 8000 && (rig.world.now - started).count() < 12000);
    }
    {
        // The second gateway sees another port: strict, decided by its response.
        Rig rig;
        rig.world.servers.serviceRules[logon::SERVICE_NAT_DETECTION] = simulated::ServiceRule{.port = 4020, .askAgainFirst = true};
        rig.world.secondGateway.consolePublicPort = 40999;
        CheckState("a sign-in behind a NAT that maps by destination", rig.SignInFirst(), SignInState::SIGNED_IN);
        Check("reads strict at once", live::DescribeNATType(live::GetNATType()), "strict");
    }
}

// The stored users come in the order a console lists them: the one that started a sign-in last first, whatever became
// of the sign-in; users with one time and users that never signed in keep the order of the disk's slots.
std::string ListStoredUsers()
{
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    std::string names;
    for (size_t index = 0; index < count; index++)
        names += std::string(index > 0 ? ", " : "") + stored[index].gamertag.data();
    return names;
}

void TestStoredUserOrder()
{
    Rig rig;
    std::string first = rig.first.gamertag.data();
    std::string second = rig.second.gamertag.data();
    std::string locked = rig.locked.gamertag.data();
    Check("before any sign-in: the order of the disk's slots", ListStoredUsers(), first + ", " + second + ", " + locked);
    Check("and no file of sign-in times", rig.world.tickets.GetFile(ticket_cache::CacheKind::LOGON_TIMES).empty());

    live::SignInOptions options;
    options.players[0].user = rig.second.userId;
    rig.world.network.ready = false;
    CheckResult("a sign-in the network refuses", rig.Start(options), live::Result::NO_NETWORK);
    Check("moves no user", ListStoredUsers(), first + ", " + second + ", " + locked);
    rig.world.network.ready = true;
    CheckResult("a sign-in of the second user starts", rig.Start(options), live::Result::SUCCESS);
    Check("Start alone moves no user", ListStoredUsers(), first + ", " + second + ", " + locked);
    static_cast<void>(live::Update());
    Check("the sign-in's first step moves the user to the front, before anything is sent",
          ListStoredUsers() == second + ", " + first + ", " + locked && rig.world.network.history.empty());
    CheckState("the sign-in completes", rig.Settle(), SignInState::SIGNED_IN);
    live::SignOut();
    rig.Run(Milliseconds(500));

    // A sign-in that fails counts as well.
    rig.world.Advance(Milliseconds(60000));
    rig.world.servers.silent = true;
    options.players[0].user = rig.locked.userId;
    options.players[0].passcode = PASSCODE;
    options.players[1].user = rig.first.userId;
    CheckResult("a sign-in of the third and the first user starts", rig.Start(options), live::Result::SUCCESS);
    CheckState("and fails", rig.Settle(), SignInState::FAILED);
    Check("both are ahead of the second, in the order of their slots", ListStoredUsers(), first + ", " + locked + ", " + second);
    rig.world.servers.silent = false;
    live::SignOut();

    // The order follows the console's clock.
    rig.world.environment.systemTime -= 3600ULL * 10'000'000;
    options = live::SignInOptions{};
    options.players[0].user = rig.locked.userId;
    options.players[0].passcode = PASSCODE;
    CheckResult("a sign-in after the clock was set back", rig.Start(options), live::Result::SUCCESS);
    static_cast<void>(live::Update());
    Check("puts its user behind the users of later times", ListStoredUsers(), first + ", " + second + ", " + locked);
    std::array<live::StoredUser, 2> two{};
    Check("a buffer for two users gets the first two", live::GetStoredUsers(two) == 2 && two[0].id == rig.first.userId && two[1].id == rig.second.userId);
}

// A stored user's details come from its account record and the sign-in times; deleting a user takes it off the disk
// with what the kept files hold of it, and is refused while a sign-in is under way or stands.
void TestStoredUserRemoval()
{
    Rig rig;
    live::StoredUserDetails details{};
    CheckResult("the details of a stored user", live::GetStoredUserDetails(rig.locked.userId, &details), live::Result::SUCCESS);
    Check("its id, gamertag and pass code flag",
          details.id == rig.locked.userId && std::string(details.gamertag.data()) == rig.locked.gamertag.data() && details.requiresPasscode);
    Check("its domain and realm", std::string(details.domain.data()) == rig.locked.domain.data() &&
                                      std::string(details.realm.data()) == rig.locked.realm.data());
    Check("its slot, and no sign-in time before a sign-in", details.slot == 5 && details.lastSignInTime == 0);
    CheckResult("no details of a user that is not stored", live::GetStoredUserDetails(0x0009000000000999, &details), live::Result::NO_ACCOUNT);
    Check("and they are all zeros", details.id == 0 && details.gamertag[0] == '\0' && details.slot == 0);

    live::SignInOptions options;
    options.players[0].user = rig.first.userId;
    CheckResult("a sign-in of the first user starts", rig.Start(options), live::Result::SUCCESS);
    static_cast<void>(live::Update());
    CheckResult("no delete while signing in", live::DeleteStoredUser(rig.second.userId), live::Result::BUSY);
    CheckState("the sign-in completes", rig.Settle(), SignInState::SIGNED_IN);
    CheckResult("no delete while signed in", live::DeleteStoredUser(rig.second.userId), live::Result::BUSY);
    live::SignOut();
    rig.Run(Milliseconds(500));
    CheckResult("the first user's details after its sign-in", live::GetStoredUserDetails(rig.first.userId, &details), live::Result::SUCCESS);
    Check("have the time the sign-in started and slot 0", details.lastSignInTime != 0 && details.slot == 0);
    Check("the sign-in kept tickets", !rig.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());

    CheckResult("a user that is not stored is not deleted", live::DeleteStoredUser(0x0009000000000999), live::Result::NO_ACCOUNT);
    CheckResult("the first user is deleted", live::DeleteStoredUser(rig.first.userId), live::Result::SUCCESS);
    Check("the others are listed", ListStoredUsers(), std::string(rig.second.gamertag.data()) + ", " + rig.locked.gamertag.data());
    CheckResult("it has no details", live::GetStoredUserDetails(rig.first.userId, &details), live::Result::NO_ACCOUNT);
    std::array<uint64_t, 1> asked = {rig.first.userId};
    std::array<uint64_t, 1> times = {1};
    ticket_cache::LookUpLogonTimes(rig.world.tickets, rig.world.console.identity.hardDiskKey, asked, times);
    Check("its sign-in time is gone", times[0], 0);
    std::vector<std::byte> serviceTickets = rig.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET);
    bool changed = true;
    Check("no service ticket is kept",
          ticket_cache::DeleteCacheEntries(ticket_cache::CacheKind::SERVICE_TICKET, rig.world.console.identity.hardDiskKey, serviceTickets, &changed) ==
                  ticket_cache::Result::SUCCESS &&
              !changed);
    CheckResult("a second delete finds no account", live::DeleteStoredUser(rig.first.userId), live::Result::NO_ACCOUNT);
    CheckResult("the first user cannot sign in", rig.Start(options), live::Result::NO_ACCOUNT);
    options.players[0].user = rig.second.userId;
    CheckResult("another user's sign-in starts", rig.Start(options), live::Result::SUCCESS);
    CheckState("and completes", rig.Settle(), SignInState::SIGNED_IN);
    live::SignOut();
}

// --- Profiles

// The event number of a profile request's end, as TakeEvents writes it.
const std::string PROFILE_EVENT = std::to_string(static_cast<int>(EventKind::PROFILE_REQUEST_DONE)) + ":";

// Fills the rig's free account slots with accounts of their own.
void FillAccountSlots(Rig *rig)
{
    const keys::ConsoleKey &hardDiskKey = rig->world.console.identity.hardDiskKey;
    for (uint32_t number = 0; number < keys::USER_SLOT_COUNT; number++) {
        keys::AccountRecord filler = MakeAccount(0x0009000000000F00 + number, "Filler" + std::to_string(number), "PASSPORT.NET", 0x30);
        keys::CipherVector vector = MakeArray<keys::CIPHER_VECTOR_BYTES>(static_cast<uint8_t>(0xE0 + number));
        if (keys::StoreUserAccount(rig->world.console, "", hardDiskKey, filler, vector, nullptr) != keys::Result::SUCCESS)
            return;
    }
}

// A profile request is refused before anything is sent for what the console itself can tell: a gamertag the stored
// account does not take, a text longer than its field, a pass code input that is none, a sign-in under way or
// standing, a console without a free account slot, a network that does not start.
void TestProfileCalls()
{
    Rig rig;
    int opened = openCount;
    live::NewProfile profile;
    profile.gamertag = "1234567890123456";
    CheckResult("a creation with a gamertag of 16 bytes", live::StartCreateProfile(profile), live::Result::INVALID_ARGUMENT);
    profile.gamertag = "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC";
    CheckResult("a creation with a gamertag of 6 characters in 18 bytes", live::StartCreateProfile(profile), live::Result::INVALID_ARGUMENT);
    profile.gamertag = "NewPlayer";
    profile.voucher = "12345678901234567890123456";
    CheckResult("a creation with a voucher of 26 characters", live::StartCreateProfile(profile), live::Result::INVALID_ARGUMENT);
    profile.voucher = "";
    profile.passcode = PASSCODE;
    (*profile.passcode)[2] = static_cast<live::PasscodeInput>(7);
    CheckResult("a creation with a pass code input that is none", live::StartCreateProfile(profile), live::Result::INVALID_ARGUMENT);
    (*profile.passcode)[2] = static_cast<live::PasscodeInput>(0);
    CheckResult("a creation with a pass code input of 0", live::StartCreateProfile(profile), live::Result::INVALID_ARGUMENT);
    live::ProfileRecovery recovery;
    CheckResult("a recovery without a gamertag", live::StartRecoverProfile(recovery), live::Result::INVALID_ARGUMENT);
    recovery.gamertag = "NewPlayer";
    recovery.telephoneExtension = "123456789012";
    CheckResult("a recovery with a telephone extension of 12 characters", live::StartRecoverProfile(recovery), live::Result::INVALID_ARGUMENT);
    CheckResult("a check of no gamertag", live::StartCheckGamertag(""), live::Result::INVALID_ARGUMENT);
    CheckResult("a check of a gamertag of 16 bytes", live::StartCheckGamertag("1234567890123456"), live::Result::INVALID_ARGUMENT);
    Check("no refused call opened the services, left an event or a running request",
          openCount == opened && TakeEvents().empty() && live::GetProfileRequestResult() == live::Result::SUCCESS);

    // While a sign-in is under way or stands.
    profile = live::NewProfile{};
    profile.gamertag = "NewPlayer";
    recovery = live::ProfileRecovery{};
    recovery.gamertag = "NewPlayer";
    live::SignInOptions options;
    options.players[0].user = rig.first.userId;
    CheckResult("a sign-in of the first user starts", rig.Start(options), live::Result::SUCCESS);
    CheckResult("no creation while signing in", live::StartCreateProfile(profile), live::Result::BUSY);
    CheckResult("no recovery while signing in", live::StartRecoverProfile(recovery), live::Result::BUSY);
    CheckResult("no gamertag check while signing in", live::StartCheckGamertag("NewPlayer"), live::Result::BUSY);
    CheckState("the sign-in completes", rig.Settle(), SignInState::SIGNED_IN);
    CheckResult("no creation while signed in", live::StartCreateProfile(profile), live::Result::BUSY);
    CheckResult("no recovery while signed in", live::StartRecoverProfile(recovery), live::Result::BUSY);
    CheckResult("no gamertag check while signed in", live::StartCheckGamertag("NewPlayer"), live::Result::BUSY);
    CheckState("and the sign-in stands", live::GetSignInState(), SignInState::SIGNED_IN);
    live::SignOut();
    rig.Run(Milliseconds(500));
    static_cast<void>(TakeEvents());

    // A console without a free account slot is told before the service is asked.
    FillAccountSlots(&rig);
    uint32_t ticketDatagrams = live::GetDiagnostics().ticketDatagramsSent;
    size_t sent = rig.world.network.sent.size();
    int sectorWrites = rig.world.console.sectorWrites;
    CheckResult("a creation on a full console", live::StartCreateProfile(profile), live::Result::NO_FREE_SLOT);
    CheckResult("a recovery on a full console", live::StartRecoverProfile(recovery), live::Result::NO_FREE_SLOT);
    rig.Run(Milliseconds(500));
    Check("sent nothing, wrote nothing and left no event",
          live::GetDiagnostics().ticketDatagramsSent == ticketDatagrams && rig.world.network.sent.size() == sent &&
              rig.world.console.sectorWrites == sectorWrites && TakeEvents().empty());
    Check("and no request runs", live::GetProfileRequestResult() != live::Result::RUNNING);
    rig.world.console.readFails = true;
    CheckResult("a creation on a disk that cannot be read", live::StartCreateProfile(profile), live::Result::FAILED);
    rig.world.console.readFails = false;
}

// A simulated accounts service behind the rig's gateway: it notes each request and answers with the status, the
// X-Err code and the body set here.
struct AccountsService {
    explicit AccountsService(Rig *rig)
    {
        rig->world.servers.serviceRules[logon::SERVICE_ACCOUNTS] = simulated::ServiceRule{.port = 105};
        std::function<Bytes(const simulated::SeenCall &)> others = rig->server.answer;
        rig->server.answer = [this, others](const simulated::SeenCall &request) {
            if (request.requestLine.find("/xuacs/") == std::string::npos)
                return others(request);
            seen.push_back(request);
            // A reply that promises a body and never sends it.
            if (holdsReply)
                return simulated::MakeReply(200, {}, {"Content-Length: 68"}, false);
            std::vector<std::string> headers;
            if (hasCode) {
                char line[32];
                std::snprintf(line, sizeof(line), "X-Err: %08X", static_cast<unsigned>(code));
                headers.push_back(line);
            }
            if (!codeLine.empty())
                headers.push_back(codeLine);
            return simulated::MakeReply(status, body, headers);
        };
    }

    // The 68 bytes a creation and a recovery are answered with.
    void AnswerAccount(const keys::AccountRecord &account)
    {
        body.assign(accounts::ACCOUNT_REPLY_BYTES, std::byte{0});
        WriteLittleEndian<uint64_t>(body, 0, account.userId);
        std::memcpy(body.data() + 0x08, account.key.data(), account.key.size());
        std::memcpy(body.data() + 0x18, account.domain.data(), account.domain.size());
        std::memcpy(body.data() + 0x2C, account.realm.data(), account.realm.size());
    }

    uint32_t status = 200;
    bool holdsReply = false;
    bool hasCode = false;
    uint32_t code = 0;
    std::string codeLine;  // an X-Err line as the service spells it, in place of the code above
    Bytes body;
    std::vector<simulated::SeenCall> seen;
};

// Runs frames until the profile request has ended, five minutes at most; returns the events of those frames.
std::string SettleProfileRequest(Rig *rig)
{
    std::string events;
    for (int frame = 0; frame < 3000 && live::GetProfileRequestResult() == live::Result::RUNNING; frame++) {
        static_cast<void>(rig->Frame());
        events += TakeEvents();
    }
    return events;
}

// A counted string as an accounts request carries it.
Bytes MakeCountedText(std::string_view text)
{
    Bytes bytes = {static_cast<std::byte>(text.size() & 0xFF), static_cast<std::byte>(text.size() >> 8)};
    Bytes characters = ToBytes(text);
    bytes.insert(bytes.end(), characters.begin(), characters.end());
    return bytes;
}

// A profile request runs on a sign-in of the console alone, which asks for the accounts service only and sends its
// gateway nothing until the request does: the request's first segment starts the key exchange of the service's own
// association. While it runs every other use of the sign-in is refused. A creation's reply becomes a stored profile
// that signs in; the service's refusal reaches the title as its code; a reply that is cut short stores nothing; a
// gateway that does not answer ends the request; a cancelled request leaves no event.
void TestProfileRequest()
{
    {
        Rig rig;
        networkStarts = false;
        live::NewProfile profile;
        profile.gamertag = "NewPlayer";
        CheckResult("a creation without a network", live::StartCreateProfile(profile), live::Result::NO_NETWORK);
        Check("leaves no request and no event", live::GetProfileRequestResult() != live::Result::RUNNING && TakeEvents().empty());
        networkStarts = true;
    }
    {
        Rig rig;
        AccountsService service(&rig);
        keys::AccountRecord issued = MakeAccount(0x0009000000000DEF, "NewPlayer", "PASSPORT.NET", 0x44);
        service.AnswerAccount(issued);
        live::NewProfile profile;
        profile.gamertag = "NewPlayer";
        profile.passcode = PASSCODE;
        profile.voucher = "VOUCHER-1";
        profile.countryId = 103;
        CheckResult("a creation starts", live::StartCreateProfile(profile), live::Result::SUCCESS);
        CheckResult("its state is under way", live::GetProfileRequestResult(), live::Result::RUNNING);
        CheckState("the title stays signed out", live::GetSignInState(), SignInState::SIGNED_OUT);
        CheckResult("a second creation is refused", live::StartCreateProfile(profile), live::Result::BUSY);
        CheckResult("a gamertag check is refused", live::StartCheckGamertag("NewPlayer"), live::Result::BUSY);
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        CheckResult("a sign-in is refused", rig.Start(options), live::Result::BUSY);
        CheckResult("a delete is refused", live::DeleteStoredUser(rig.second.userId), live::Result::BUSY);
        CheckResult("clearing the tickets is refused", live::ClearKeptTickets(), live::Result::BUSY);
        std::string events = SettleProfileRequest(&rig);
        const simulated::SeenRequest *asked = rig.world.servers.seen.empty() ? nullptr : &rig.world.servers.seen.back();
        Check("the sign-in asked the ticket servers for the accounts service alone",
              asked != nullptr && asked->services.serviceIds[0] == logon::SERVICE_ACCOUNTS && asked->services.serviceIds[1] == 0);
        Check("and named no user", asked != nullptr && asked->services.userIds == std::array<uint64_t, kerberos::MAX_USERS>{});
        Check("one key exchange went to the service's gateway", rig.world.gateway.exchanges.size(), 1);
        Check("as an association that is not the sign-in's, without users",
              !rig.world.gateway.exchanges.empty() && !rig.world.gateway.exchanges[0].fields.logonGateway &&
                  rig.world.gateway.exchanges[0].fields.userSlots == gateway::UserSlots{});
        Check("the service got one request", service.seen.size(), 1);
        const simulated::SeenCall request = service.seen.empty() ? simulated::SeenCall{} : service.seen[0];
        Check("at the service's port", request.port, 105);
        Check("a POST of the creation's path", request.requestLine, "POST /xuacs/createowneracct.ashx HTTP/1.0");
        Check("in the name of the accounts service", Contains(request.headers, "User-Agent: 5/1.00.5849") && Contains(request.headers, "Content-type: xon/5"));
        // The machine's id, no title, no birth date, no offers, the country, the console's language, no card; then the
        // gamertag, seventeen empty strings and the voucher.
        Bytes wanted = {std::byte{0x34}, std::byte{0x12}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0xFA}};
        wanted.resize(0x22, std::byte{0});
        wanted[0x16] = std::byte{103};
        wanted[0x17] = std::byte{3};
        Bytes gamertag = MakeCountedText("NewPlayer");
        wanted.insert(wanted.end(), gamertag.begin(), gamertag.end());
        wanted.resize(wanted.size() + 2 * 17, std::byte{0});
        Bytes voucher = MakeCountedText("VOUCHER-1");
        wanted.insert(wanted.end(), voucher.begin(), voucher.end());
        Check("the request's body", Dump(request.body), Dump(wanted));
        Check("the pass code is nowhere in it", std::search(request.body.begin(), request.body.end(), std::begin(PASSCODE_BYTES), std::end(PASSCODE_BYTES)) ==
                                                    request.body.end());
        CheckResult("the creation succeeded", live::GetProfileRequestResult(), live::Result::SUCCESS);
        Check("with one event", events, PROFILE_EVENT + live::DescribeResult(live::Result::SUCCESS));
        live::StoredUser stored{};
        Check("the new profile", live::GetNewProfile(&stored) && stored.id == issued.userId && std::string(stored.gamertag.data()) == "NewPlayer" &&
                                     stored.requiresPasscode);
        Check("is listed in the first free slot's place",
              ListStoredUsers(), std::string(rig.first.gamertag.data()) + ", NewPlayer, " + rig.second.gamertag.data() + ", " + rig.locked.gamertag.data());
        live::StoredUserDetails details{};
        CheckResult("its details", live::GetStoredUserDetails(issued.userId, &details), live::Result::SUCCESS);
        Check("have the domain and the realm the service gave", details.slot == 1 && std::string(details.domain.data()) == "xbox.com" &&
                                                                    std::string(details.realm.data()) == "PASSPORT.NET");
        Check("no service code is kept", live::GetProfileServiceCode() == 0);
        CheckState("the title is still signed out", live::GetSignInState(), SignInState::SIGNED_OUT);
        rig.Run(Milliseconds(300));
        Check("the request's sign-in ended and told the gateway", CountDeletes(rig.world.gateway) == 1 && !rig.world.gateway.hasAssociation);

        // The stored profile signs in with the key the service issued.
        rig.world.servers.principals[ClientNameOf(issued)] = simulated::Principal{issued.key, issued.gamertag.data()};
        rig.service.users[issued.userId] = simulated::ServiceUser{};
        options.players[0].user = issued.userId;
        options.players[0].passcode = PASSCODE;
        CheckResult("the new profile's sign-in starts", rig.Start(options), live::Result::SUCCESS);
        CheckState("and completes", rig.Settle(), SignInState::SIGNED_IN);
        live::SignOut();
        rig.Run(Milliseconds(500));
        static_cast<void>(TakeEvents());

        // The service refuses: its code is the title's, whatever the body holds.
        service.hasCode = true;
        service.code = 0x80154001;
        profile.gamertag = "Another";
        CheckResult("a second creation starts", live::StartCreateProfile(profile), live::Result::SUCCESS);
        events = SettleProfileRequest(&rig);
        CheckResult("a creation the service refuses", live::GetProfileRequestResult(), live::Result::SERVICE_FAILED);
        Check("ends with one event", events, PROFILE_EVENT + live::DescribeResult(live::Result::SERVICE_FAILED));
        Check("the service's code reaches the title unchanged", Hex(live::GetProfileServiceCode()), "0x80154001");
        Check("and is not the sign-in's code", Hex(live::GetServiceCode()), "0x00000000");
        Check("and nothing was stored", !live::GetNewProfile(&stored) && ListStoredUsers().find("Another") == std::string::npos);

        // A status of 500 without a code.
        service.hasCode = false;
        service.status = 500;
        CheckResult("a third creation starts", live::StartCreateProfile(profile), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        Check("a failure status without a code", std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " + Hex(live::GetProfileServiceCode()),
              std::string(live::DescribeResult(live::Result::INVALID_REPLY)) + " 0x8007042A");

        // A reply that ends before the record does.
        service.status = 200;
        service.body.resize(accounts::ACCOUNT_REPLY_BYTES - 1);
        CheckResult("a fourth creation starts", live::StartCreateProfile(profile), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        Check("a reply that is cut short is a failure", std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " +
                                                            Hex(live::GetProfileServiceCode()),
              std::string(live::DescribeResult(live::Result::INVALID_REPLY)) + " 0x80004005");
        Check("stores nothing", !live::GetNewProfile(&stored) && ListStoredUsers().find("Another") == std::string::npos);

        // Replies that must never become a profile: a refusal whose code is spelled with a prefix over a record of
        // zeros, a record of zeros alone, a user id of 0, a key of zeros.
        keys::AccountRecord noUser = MakeAccount(0, "Another", "PASSPORT.NET", 0x47);
        keys::AccountRecord noKey = MakeAccount(0x0009000000000DF2, "Another", "PASSPORT.NET", 0x47);
        noKey.key = keys::AccountKey{};
        struct BadReply {
            const char *name;
            const char *codeLine;
            Bytes body;
        };
        service.AnswerAccount(noUser);
        Bytes noUserBody = service.body;
        service.AnswerAccount(noKey);
        Bytes noKeyBody = service.body;
        const BadReply badReplies[] = {
            {"a refusal spelled with a 0x prefix over a record of zeros", "X-Err: 0x80154001", Bytes(accounts::ACCOUNT_REPLY_BYTES)},
            {"a refusal with text after its digits", "X-Err: 80154001 name taken", Bytes(accounts::ACCOUNT_REPLY_BYTES)},
            {"a record of zeros without a code", "", Bytes(accounts::ACCOUNT_REPLY_BYTES)},
            {"a record with the user id 0", "", noUserBody},
            {"a record with a key of zeros", "", noKeyBody},
        };
        for (const BadReply &bad : badReplies) {
            service.codeLine = bad.codeLine;
            service.body = bad.body;
            int sectorWrites = rig.world.console.sectorWrites;
            std::string usersBefore = ListStoredUsers();
            CheckResult(std::string("a creation starts for ") + bad.name, live::StartCreateProfile(profile), live::Result::SUCCESS);
            events = SettleProfileRequest(&rig);
            Check(std::string(bad.name) + " ends the creation as a failure",
                  std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " + Hex(live::GetProfileServiceCode()) + " " + events,
                  std::string(live::DescribeResult(live::Result::INVALID_REPLY)) + " 0x80004005 " + PROFILE_EVENT +
                      live::DescribeResult(live::Result::INVALID_REPLY));
            Check(std::string(bad.name) + " stores nothing",
                  !live::GetNewProfile(&stored) && rig.world.console.sectorWrites == sectorWrites && ListStoredUsers() == usersBefore);
        }
        service.codeLine.clear();
        service.body.assign(1, std::byte{0});
        service.codeLine = "X-Err: 0x80154002";
        CheckResult("a gamertag check starts for a refusal spelled with a prefix", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        Check("it is a failure too", std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " + Hex(live::GetProfileServiceCode()),
              std::string(live::DescribeResult(live::Result::INVALID_REPLY)) + " 0x80004005");
        service.codeLine.clear();
        static_cast<void>(TakeEvents());

        // A service that writes its refusal's code in decimal over a record of zeros: a refusal with the real code.
        live::ProfileRecovery refused;
        refused.gamertag = "NewPlayer";
        service.codeLine = "X-Err: 2148864009";
        service.body.assign(580, std::byte{0});
        live::SetLogLevel(live::LogLevel::STATES);
        CheckResult("a recovery starts at a service that writes its codes in decimal", live::StartRecoverProfile(refused), live::Result::SUCCESS);
        events = SettleProfileRequest(&rig);
        Check("it ends as the service's refusal, with the code", std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " +
                                                                     Hex(live::GetProfileServiceCode()),
              std::string(live::DescribeResult(live::Result::SERVICE_FAILED)) + " 0x80151009");
        Check("with a line in the log", std::ranges::any_of(logLines, [](const std::string &line) {
            return line.find("wrote its code in decimal: read as 0x80151009") != std::string::npos;
        }));
        live::SetLogLevel(live::LogLevel::NONE);
        service.codeLine = "X-Err: 80151009";
        CheckResult("the same code in hexadecimal", live::StartRecoverProfile(refused), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        Check("ends the same way", std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " + Hex(live::GetProfileServiceCode()),
              std::string(live::DescribeResult(live::Result::SERVICE_FAILED)) + " 0x80151009");
        service.codeLine.clear();
        static_cast<void>(TakeEvents());

        // A code above zero is no refusal of a creation.
        keys::AccountRecord another = MakeAccount(0x0009000000000DF1, "Another", "PASSPORT.NET", 0x46);
        service.AnswerAccount(another);
        service.hasCode = true;
        service.code = 0x00150001;
        profile.passcode.reset();
        CheckResult("a fifth creation starts", live::StartCreateProfile(profile), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        CheckResult("a creation answered with a code above zero", live::GetProfileRequestResult(), live::Result::SUCCESS);
        Check("is stored, without a pass code", live::GetNewProfile(&stored) && stored.id == another.userId && !stored.requiresPasscode &&
                                                    live::GetProfileServiceCode() == 0);
        static_cast<void>(TakeEvents());

        // A gamertag check: the names and a code above zero come to the title.
        service.body = {std::byte{2}, std::byte{0}, std::byte{4}, std::byte{'N'}, std::byte{'e'}, std::byte{'w'}, std::byte{'1'},
                        std::byte{4}, std::byte{'N'}, std::byte{'e'}, std::byte{'w'}, std::byte{'2'}};
        size_t requests = service.seen.size();
        CheckResult("a gamertag check starts", live::StartCheckGamertag("NewPlayer", 103), live::Result::SUCCESS);
        events = SettleProfileRequest(&rig);
        CheckResult("it is answered", live::GetProfileRequestResult(), live::Result::SUCCESS);
        Check("with one event", events, PROFILE_EVENT + live::DescribeResult(live::Result::SUCCESS));
        Check("the service's code above zero is passed on", Hex(live::GetProfileServiceCode()), "0x00150001");
        std::array<live::GamertagName, live::MAX_GAMERTAG_NAMES> names{};
        Check("with the names", live::GetGamertagNames(names) == 2 && std::string(names[0].data()) == "New1" && std::string(names[1].data()) == "New2");
        Check("into room for one", live::GetGamertagNames(std::span(names).first(1)), 2);
        Bytes reservation = {std::byte{0x34}, std::byte{0x12}, std::byte{0}, std::byte{0}, std::byte{0},  std::byte{0}, std::byte{0}, std::byte{0xFA},
                             std::byte{103},  std::byte{8},    std::byte{0}};
        reservation.insert(reservation.end(), gamertag.begin(), gamertag.end());
        Check("its request: the machine's id, the country, eight names wanted, the gamertag",
              service.seen.size() == requests + 1 && service.seen.back().requestLine == "POST /xuacs/reservename.ashx HTTP/1.0" &&
                  Dump(service.seen.back().body) == Dump(reservation));
        Check("stored no profile", !live::GetNewProfile(&stored));

        // A recovery of an account the console holds: its slot, the new key, and no kept ticket.
        Check("the earlier sign-in kept tickets", !rig.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());
        keys::AccountRecord renewed = issued;
        renewed.key = MakeArray<16>(0x57);
        service.AnswerAccount(renewed);
        service.hasCode = false;
        live::ProfileRecovery recovery;
        recovery.gamertag = "NewPlayer";
        recovery.telephoneNumber = "5550100";
        recovery.postalCode = "98052";
        CheckResult("a recovery starts", live::StartRecoverProfile(recovery), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        CheckResult("it succeeded", live::GetProfileRequestResult(), live::Result::SUCCESS);
        Bytes proof = {std::byte{0x34}, std::byte{0x12}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0xFA}};
        for (std::string_view text : {"NewPlayer", "", "5550100", "", "98052", "", ""}) {
            Bytes counted = MakeCountedText(text);
            proof.insert(proof.end(), counted.begin(), counted.end());
        }
        Check("its request: the machine's id and the seven strings",
              service.seen.back().requestLine == "POST /xuacs/restoreaccount.ashx HTTP/1.0" && Dump(service.seen.back().body) == Dump(proof));
        keys::AccountRecord record;
        Check("the profile is replaced in its slot, with the new key and no pass code",
              keys::FindUserAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, issued.userId, &record) == 1u &&
                  record.key == renewed.key && record.userOptions == 0);
        std::vector<std::byte> serviceTickets = rig.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET);
        bool changed = true;
        Check("and no service ticket is kept",
              ticket_cache::DeleteCacheEntries(ticket_cache::CacheKind::SERVICE_TICKET, rig.world.console.identity.hardDiskKey, serviceTickets, &changed) ==
                      ticket_cache::Result::SUCCESS &&
                  !changed);
        static_cast<void>(TakeEvents());

        // A gateway that does not answer the key exchange.
        rig.world.gateway.silentExchanges = 1000;
        size_t exchanges = rig.world.gateway.exchanges.size();
        requests = service.seen.size();
        // The recovery cleared the kept tickets: the sign-ins from here on fetch new ones, and each is a first asking.
        rig.world.servers.ticketGrantingRequests = 0;
        CheckResult("a check starts with a gateway that does not answer", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        events = SettleProfileRequest(&rig);
        CheckResult("it ends when the exchange has failed", live::GetProfileRequestResult(), live::Result::SERVICE_UNREACHABLE);
        Check("with one event", events, PROFILE_EVENT + live::DescribeResult(live::Result::SERVICE_UNREACHABLE));
        Check("after five initiator messages", rig.world.gateway.exchanges.size() - exchanges, 5);
        Check("and no request", service.seen.size(), requests);
        rig.world.gateway.silentExchanges = 0;

        // A service that takes the request and does not finish its reply: the request has 180 seconds, and is sent once.
        service.holdsReply = true;
        rig.server.closeAfterReply = false;
        rig.world.servers.ticketGrantingRequests = 0;
        requests = service.seen.size();
        CheckResult("a check starts with a service that does not answer", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        Milliseconds started = rig.world.now;
        static_cast<void>(SettleProfileRequest(&rig));
        CheckResult("it ends without the service's answer", live::GetProfileRequestResult(), live::Result::TIMED_OUT);
        Check("180 seconds after the request went out", (rig.world.now - started).count() >= 180000 && (rig.world.now - started).count() <= 182000);
        Check("and was sent once", service.seen.size(), requests + 1);
        service.holdsReply = false;
        rig.server.closeAfterReply = true;
        static_cast<void>(TakeEvents());

        // A cancelled request.
        rig.world.servers.ticketGrantingRequests = 0;
        CheckResult("a gamertag check starts", live::StartCheckGamertag("NewPlayer", 103), live::Result::SUCCESS);
        static_cast<void>(rig.Frame());
        live::CancelProfileRequest();
        CheckResult("a cancelled request says so", live::GetProfileRequestResult(), live::Result::CANCELLED);
        rig.Run(Milliseconds(1000));
        Check("and leaves no event", TakeEvents().empty());
        live::CancelProfileRequest();
        CheckResult("a recovery starts after it", live::StartRecoverProfile(recovery), live::Result::SUCCESS);
        // Shutdown, in the rig's destructor, ends the recovery under way.
    }
    // A console the service does not know: a profile request and a user's sign-in both say so, at once.
    {
        Rig rig;
        AccountsService service(&rig);
        rig.world.servers.principals.erase(SERIAL_NUMBER);
        rig.world.servers.principals.erase("SN.123456789012@xbox.com");
        live::SetLogLevel(live::LogLevel::STATES);
        Milliseconds started = rig.world.now;
        CheckResult("a gamertag check starts on a console the service does not know", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        std::string events = SettleProfileRequest(&rig);
        CheckResult("it ends with a result of its own", live::GetProfileRequestResult(), live::Result::CONSOLE_NOT_REGISTERED);
        Check("with one event, in less than a second, and no request to the service",
              events == PROFILE_EVENT + live::DescribeResult(live::Result::CONSOLE_NOT_REGISTERED) && (rig.world.now - started).count() < 1000 &&
                  service.seen.empty());
        Check("no error was left unheeded", live::GetDiagnostics().ignoredTicketServerErrors == 0 &&
                                                live::GetDiagnostics().ignoredTicketServerErrorCode == 0);
        Check("the ticket server's error is in the diagnostics and in the log",
              live::GetDiagnostics().ticketServerError == 6 && std::ranges::any_of(logLines, [](const std::string &line) {
                  return line.find("ticket server error 6") != std::string::npos;
              }));
        static_cast<void>(rig.SignInFirst());
        Check("a user's sign-in on that console", DescribeEnd(), WantedEnd(live::Result::CONSOLE_NOT_REGISTERED));
    }
    // Errors of the ticket servers that name no request are not acted on: the diagnostics count them, with their code.
    {
        Rig rig;
        rig.world.servers.errorCode = kerberos::ERROR_CLIENT_UNKNOWN;
        rig.world.servers.errorCount = 1000;
        rig.world.servers.errorTrusted = false;
        static_cast<void>(rig.SignInFirst());
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("a sign-in whose errors name no request times out", live::GetSignInResult() == live::Result::SERVICE_UNREACHABLE &&
                                                                      diagnostics.ticketServerError == 0);
        Check("the diagnostics count the errors that were not acted on, with the last one's code",
              diagnostics.ignoredTicketServerErrors >= 6 && diagnostics.ignoredTicketServerErrorCode == 6);
        xodk_live_diagnostics fromC;
        xodk_live_get_diagnostics(&fromC);
        Check("and the C API says the same", fromC.ignored_ticket_server_errors == diagnostics.ignoredTicketServerErrors &&
                                                 fromC.ignored_ticket_server_error_code == 6);
    }
    // The machine account server's three answers for a console it does not know or whose keys it refuses.
    for (int code : {kerberos::ERROR_CLIENT_UNKNOWN, kerberos::ERROR_PREAUTHENTICATION_FAILED, kerberos::ERROR_CLIENT_REVOKED}) {
        Rig rig;
        rig.world.servers.principals.erase("SN.123456789012@xbox.com");
        rig.world.servers.errorCode = code;
        rig.world.servers.errorCount = 1;
        rig.world.servers.errorForClient = SERIAL_NUMBER;
        static_cast<void>(rig.SignInFirst());
        Check("error " + std::to_string(code) + " for the console's first credentials: not registered, the code kept",
              live::GetSignInResult() == live::Result::CONSOLE_NOT_REGISTERED && live::GetDiagnostics().ticketServerError == code);
    }
    // A console that holds another service's machine account: the service answers the user and not that account. The
    // sign-in asks for a new one and goes on, and says so only to who looks.
    {
        Rig rig;
        rig.world.servers.silentForClient = "SN.123456789012@xbox.com";
        rig.world.servers.silentForClientCount = 6;
        rig.world.servers.newAccount = MakeAccount(0xFA00000000001234, "SN.123456789012", "XBOX.COM", 0x90);
        live::SetLogLevel(live::LogLevel::STATES);
        static_cast<void>(rig.SignInFirst());
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("a sign-in whose stored machine account gets no answer succeeds", live::GetSignInState() == live::SignInState::SIGNED_IN);
        Check("the diagnostics say that a new machine account was asked for", diagnostics.machineAccountRecoveryTried);
        Check("with a line at the STATES level", std::ranges::any_of(logLines, [](const std::string &line) {
            return line.find("is there and gave the machine account") != std::string::npos;
        }));
        xodk_live_diagnostics fromC;
        xodk_live_get_diagnostics(&fromC);
        Check("and the C API says the same", fromC.machine_account_recovery_tried);
    }
    {
        Rig rig;
        static_cast<void>(rig.SignInFirst());
        Check("a sign-in that needed none says so", live::GetSignInState() == live::SignInState::SIGNED_IN &&
                                                        !live::GetDiagnostics().machineAccountRecoveryTried && logLines.empty());
    }
    {
        Rig rig;
        rig.world.servers.silentForClient = "SN.123456789012@xbox.com";
        rig.world.servers.silentForClientCount = 1000;
        rig.world.servers.newAccount = MakeAccount(0xFA00000000001234, "SN.123456789012", "XBOX.COM", 0x90);
        static_cast<void>(rig.SignInFirst());
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("a service that answers the user and no machine account", DescribeEnd(), WantedEnd(live::Result::CONSOLE_NOT_REGISTERED));
        Check("the diagnostics name the machine account's step", diagnostics.machineAccountRecoveryTried && diagnostics.detailCode == 0x80151907);
    }
    {
        Rig rig;
        rig.world.servers.silentForClient = "SN.123456789012@xbox.com";
        rig.world.servers.silentForClientCount = 1000;
        rig.world.console.identity.hasOnlineKey = false;
        static_cast<void>(rig.SignInFirst());
        Check("the same on a console with nothing to ask for a machine account with", DescribeEnd(), WantedEnd(live::Result::NO_CONSOLE_CREDENTIALS));
        Check("its detail code", live::GetDiagnostics().detailCode == 0x80151905 && live::GetDiagnostics().machineAccountRecoveryTried);
    }
    // A console set up for another service: its machine account is answered with error messages that do not read, and
    // the service gives no new one. The diagnostics say that the server answered, and whose the machine account is.
    {
        Rig rig;
        keys::AccountRecord foreign = MakeAccount(0xFA00000000000077, "SN.123456789012", "XBOX.COM", 0x77);
        foreign.domain = {};
        std::memcpy(foreign.domain.data(), "insignia.live", 13);
        Check("another service's machine account is put into the console's store",
              keys::SaveMachineAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, foreign) == keys::Result::SUCCESS);
        rig.world.servers.shiftedErrorForClient = "SN.123456789012@insignia.live";
        rig.world.servers.shiftedErrorCount = 1000;
        rig.world.servers.silentForClient = SERIAL_NUMBER;
        rig.world.servers.silentForClientCount = 1000;
        static_cast<void>(rig.SignInFirst());
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("a sign-in on a console set up for another service", DescribeEnd(), WantedEnd(live::Result::CONSOLE_NOT_REGISTERED));
        Check("the replies that were not understood are counted, with their first byte",
              diagnostics.ticketRepliesNotUnderstood == 2 && diagnostics.ticketReplyNotUnderstoodType == 0x7E);
        Check("the machine account's domain and the step", std::string(diagnostics.machineAccountDomain.data()) == "insignia.live" &&
                                                               diagnostics.machineAccountRecoveryTried && diagnostics.detailCode == 0x80151907);
        xodk_live_diagnostics fromC;
        xodk_live_get_diagnostics(&fromC);
        Check("and the C API says the same", fromC.ticket_replies_not_understood == 2 && fromC.ticket_reply_not_understood_type == 0x7E &&
                                                 std::string(fromC.machine_account_domain) == "insignia.live");
    }
    // A good sign-in keeps the machine account; when other software replaces the console's, the next sign-in puts it
    // back before its first exchange. ClearKeptMachineAccounts removes the copies, ClearKeptTickets does not.
    {
        Rig rig;
        static_cast<void>(rig.SignInFirst());
        live::SignOut();
        rig.Run(Milliseconds(300));
        keys::AccountRecord foreign = MakeAccount(0xFA00000000000077, "SN.123456789012", "XBOX.COM", 0x77);
        foreign.domain = {};
        std::memcpy(foreign.domain.data(), "insignia.live", 13);
        Check("another service's machine account replaces the console's",
              keys::SaveMachineAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, foreign) == keys::Result::SUCCESS);
        CheckResult("the kept tickets are cleared", live::ClearKeptTickets(), live::Result::SUCCESS);
        live::SetLogLevel(live::LogLevel::STATES);
        static_cast<void>(rig.SignInFirst());
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("the next sign-in succeeds with the kept machine account put back",
              live::GetSignInState() == live::SignInState::SIGNED_IN && diagnostics.machineAccountRestored && !diagnostics.machineAccountRecoveryTried &&
                  diagnostics.machineAccountCopiesTried == 0);
        Check("with a line at the STATES level", std::ranges::any_of(logLines, [](const std::string &line) {
            return line.find("was written back into the console's store") != std::string::npos;
        }));
        CheckResult("the kept machine accounts are removed", live::ClearKeptMachineAccounts(), live::Result::SUCCESS);
        Check("and are gone", rig.world.tickets.GetFile(ticket_cache::CacheKind::MACHINE_ACCOUNTS).empty() &&
                                  xodk_live_clear_kept_machine_accounts() == XODK_LIVE_SUCCESS);
    }
    // The console's own account, read without a sign-in: its name and domain, none, and a disk that cannot be read.
    {
        Rig rig;
        live::ConsoleAccount account{};
        CheckResult("the stored machine account is read without a sign-in", live::GetConsoleAccount(&account), live::Result::SUCCESS);
        Check("its name as presented and its domain", std::string(account.name.data()) + "@" + account.domain.data(), "SN.123456789012@xbox.com");
        Check("no datagram was sent for it", rig.world.network.history.empty());
        xodk_live_console_account fromC;
        Check("the C API says the same", xodk_live_get_console_account(&fromC) == XODK_LIVE_SUCCESS &&
                                             std::string(fromC.name) == account.name.data() && std::string(fromC.domain) == account.domain.data());
        std::array<std::byte, keys::SECTOR_BYTES> empty{};
        Check("the machine account's sector is written over",
              rig.world.console.WriteSector(keys::LocateSector(keys::MACHINE_ACCOUNT_SECTOR, ""), empty));
        account.name[0] = 'x';
        CheckResult("a console without a machine account", live::GetConsoleAccount(&account), live::Result::NO_ACCOUNT);
        Check("gives an account of zeros", account.name[0] == '\0' && account.domain[0] == '\0');
        rig.world.console.readFails = true;
        CheckResult("a disk that cannot be read", live::GetConsoleAccount(&account), live::Result::FAILED);
        rig.world.console.readFails = false;
    }
    // A dashboard that switches the console's service puts the machine account kept for the service's domain into the
    // console's store, without a sign-in.
    {
        Rig rig;
        const keys::ConsoleKey hardDiskKey = rig.world.console.identity.hardDiskKey;
        int sectorWrites = rig.world.console.sectorWrites;
        CheckResult("no account is kept for a service the console never signed in at", live::UseConsoleAccount("xb.live"), live::Result::NO_ACCOUNT);
        CheckResult("the stored account's own domain needs nothing", live::UseConsoleAccount("XBOX.com"), live::Result::SUCCESS);
        Check("and nothing was written for either", rig.world.tickets.GetFile(ticket_cache::CacheKind::MACHINE_ACCOUNTS).empty() &&
                                                        rig.world.console.sectorWrites == sectorWrites);
        CheckResult("an empty domain", live::UseConsoleAccount(""), live::Result::INVALID_ARGUMENT);
        CheckResult("a domain longer than an account holds", live::UseConsoleAccount("a-domain-of-twenty.x"), live::Result::INVALID_ARGUMENT);
        // The console signs in, which keeps its machine account for the users' domain; then other software puts
        // another service's in its place.
        static_cast<void>(rig.SignInFirst());
        live::SignOut();
        rig.Run(Milliseconds(300));
        keys::AccountRecord foreign = MakeAccount(0xFA00000000000077, "SN.123456789012", "XBOX.COM", 0x77);
        foreign.domain = {};
        std::memcpy(foreign.domain.data(), "insignia.live", 13);
        Check("another service's machine account replaces the console's",
              keys::SaveMachineAccount(rig.world.console, "", hardDiskKey, foreign) == keys::Result::SUCCESS);
        size_t datagrams = rig.world.network.history.size();
        CheckResult("the account kept for the first service is put back", live::UseConsoleAccount("xbox.com"), live::Result::SUCCESS);
        live::ConsoleAccount account{};
        Check("the console's store holds it again", live::GetConsoleAccount(&account) == live::Result::SUCCESS &&
                                                        std::string(account.domain.data()) == "xbox.com");
        std::array<keys::AccountRecord, ticket_cache::MACHINE_ACCOUNT_SLOTS> copies;
        Check("the displaced account is kept without a service",
              ticket_cache::ListUnassignedMachineAccounts(rig.world.tickets, hardDiskKey, copies) == 1 &&
                  std::string(copies[0].domain.data()) == "insignia.live");
        Check("without a datagram", rig.world.network.history.size(), datagrams);
        Check("the C API does the same", xodk_live_use_console_account("xbox.com") == XODK_LIVE_SUCCESS &&
                                             xodk_live_use_console_account("xb.live") == XODK_LIVE_NO_ACCOUNT &&
                                             xodk_live_use_console_account(nullptr) == XODK_LIVE_INVALID_ARGUMENT);
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        CheckResult("a sign-in starts", rig.Start(options), live::Result::SUCCESS);
        CheckResult("the account cannot be changed while it runs", live::UseConsoleAccount("insignia.live"), live::Result::BUSY);
    }
    // A dashboard that unregisters the console from a service removes that service's machine account, stored and kept,
    // and leaves the other services' and the users.
    {
        Rig rig;
        const keys::ConsoleKey hardDiskKey = rig.world.console.identity.hardDiskKey;
        auto HasStored = []() {
            live::ConsoleAccount account{};
            return live::GetConsoleAccount(&account) == live::Result::SUCCESS;
        };
        static_cast<void>(rig.SignInFirst());
        CheckResult("no machine account is deleted while signed in", live::DeleteConsoleAccount("xbox.com"), live::Result::BUSY);
        live::SignOut();
        rig.Run(Milliseconds(300));
        keys::AccountRecord foreign = MakeAccount(0xFA00000000000077, "SN.123456789012", "XBOX.COM", 0x77);
        foreign.domain = {};
        std::memcpy(foreign.domain.data(), "insignia.live", 13);
        Check("another service's machine account replaces the console's, whose copy stays",
              keys::SaveMachineAccount(rig.world.console, "", hardDiskKey, foreign) == keys::Result::SUCCESS);
        CheckResult("the first service's is put back, which keeps the other's as a copy", live::UseConsoleAccount("xbox.com"), live::Result::SUCCESS);
        Check("the console holds both services' accounts and no third's",
              live::HasConsoleAccount("XBOX.com") && live::HasConsoleAccount("insignia.live") && !live::HasConsoleAccount("xb.live"));
        int sectorWrites = rig.world.console.sectorWrites;
        CheckResult("a service the console has no account of", live::DeleteConsoleAccount("xb.live"), live::Result::NO_ACCOUNT);
        CheckResult("an empty domain", live::DeleteConsoleAccount(""), live::Result::INVALID_ARGUMENT);
        CheckResult("a domain longer than an account holds", live::DeleteConsoleAccount("a-domain-of-twenty.x"), live::Result::INVALID_ARGUMENT);
        CheckResult("a copy no sign-in has proved is put back by its domain", live::UseConsoleAccount("insignia.live"), live::Result::SUCCESS);
        CheckResult("and the first service's again", live::UseConsoleAccount("xbox.com"), live::Result::SUCCESS);
        sectorWrites = rig.world.console.sectorWrites;
        CheckResult("a service whose account is a copy alone", live::DeleteConsoleAccount("Insignia.live"), live::Result::SUCCESS);
        Check("its copy is gone and the stored account was not touched",
              !live::HasConsoleAccount("insignia.live") && HasStored() && rig.world.console.sectorWrites == sectorWrites);
        CheckResult("so a switch to that service finds none", live::UseConsoleAccount("insignia.live"), live::Result::NO_ACCOUNT);
        std::array<live::StoredUser, live::MAX_STORED_USERS> users{};
        size_t userCount = live::GetStoredUsers(users);
        CheckResult("the stored account's service", live::DeleteConsoleAccount("XBOX.com"), live::Result::SUCCESS);
        Check("the console stores no account and keeps no copy", !HasStored() && !live::HasConsoleAccount("xbox.com"));
        std::array<std::byte, keys::SECTOR_BYTES> sector{};
        Check("nothing of the record is left in its sector",
              rig.world.console.ReadSector(keys::LocateSector(keys::MACHINE_ACCOUNT_SECTOR, ""), sector) &&
                  std::ranges::search(sector, std::as_bytes(std::span("SN.123456789012", 15))).empty());
        Check("the users stay", userCount > 0 && live::GetStoredUsers(users) == userCount);
        CheckResult("a second time finds none", live::DeleteConsoleAccount("xbox.com"), live::Result::NO_ACCOUNT);
        Check("the C API says the same", !xodk_live_has_console_account("xbox.com") && !xodk_live_has_console_account(nullptr) &&
                                             xodk_live_delete_console_account("xbox.com") == XODK_LIVE_NO_ACCOUNT &&
                                             xodk_live_delete_console_account(nullptr) == XODK_LIVE_INVALID_ARGUMENT);
        // The service gives the console a new account at the next sign-in.
        rig.world.servers.newAccount = MakeAccount(0xFA00000000001234, "SN.123456789012", "XBOX.COM", 0x90);
        static_cast<void>(rig.SignInFirst());
        Check("the next sign-in there gets a new account", live::GetSignInState() == live::SignInState::SIGNED_IN &&
                                                               live::GetDiagnostics().machineAccountCreated && HasStored());
    }
    // A profile request signs the console in alone. At a service that answers the stored machine account of another
    // service with errors that do not read, the request's sign-in asks for a new account and goes on; where the
    // service gives none, the request ends with the machine account's result, in seconds.
    {
        Rig rig;
        AccountsService service(&rig);
        keys::AccountRecord foreign = MakeAccount(0xFA00000000000077, "SN.123456789012", "XBOX.COM", 0x77);
        foreign.domain = {};
        std::memcpy(foreign.domain.data(), "insignia.live", 13);
        Check("another service's machine account is put into the console's store",
              keys::SaveMachineAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, foreign) == keys::Result::SUCCESS);
        rig.world.servers.shiftedErrorForClient = "SN.123456789012@insignia.live";
        rig.world.servers.shiftedErrorCount = 1000;
        rig.world.servers.newAccount = MakeAccount(0xFA00000000001234, "SN.123456789012", "XBOX.COM", 0x90);
        service.body = {std::byte{1}, std::byte{0}, std::byte{4}, std::byte{'N'}, std::byte{'e'}, std::byte{'w'}, std::byte{'1'}};
        CheckResult("a gamertag check starts on a console set up for another service", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        CheckResult("it is answered: the console got a machine account of this service", live::GetProfileRequestResult(), live::Result::SUCCESS);
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("after two replies that were not understood", diagnostics.machineAccountRecoveryTried && diagnostics.ticketRepliesNotUnderstood == 2);
        live::ConsoleAccount account{};
        Check("the console's account is the new one", live::GetConsoleAccount(&account) == live::Result::SUCCESS &&
                                                          std::string(account.domain.data()) == "xbox.com");
        CheckResult("and is kept for its domain: a dashboard finds it there", live::UseConsoleAccount("xbox.com"), live::Result::SUCCESS);
    }
    {
        Rig rig;
        AccountsService service(&rig);
        keys::AccountRecord foreign = MakeAccount(0xFA00000000000077, "SN.123456789012", "XBOX.COM", 0x77);
        foreign.domain = {};
        std::memcpy(foreign.domain.data(), "insignia.live", 13);
        Check("another service's machine account is put into the console's store",
              keys::SaveMachineAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, foreign) == keys::Result::SUCCESS);
        rig.world.servers.shiftedErrorForClient = "SN.123456789012@insignia.live";
        rig.world.servers.shiftedErrorCount = 1000;
        rig.world.servers.principals.erase(SERIAL_NUMBER);
        Milliseconds started = rig.world.now;
        CheckResult("a gamertag check starts at a service that gives the console no account", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        CheckResult("it ends with the machine account's result", live::GetProfileRequestResult(), live::Result::CONSOLE_NOT_REGISTERED);
        Check("in seconds, with the other service's domain in the diagnostics",
              (rig.world.now - started).count() < 8000 && std::string(live::GetDiagnostics().machineAccountDomain.data()) == "insignia.live" &&
                  service.seen.empty());
    }
    // The console's account alone, for a dashboard that has switched the console's service.
    {
        Rig rig;
        auto Settle = [&rig]() {
            std::string events;
            for (int frame = 0; frame < 3000 && live::GetConsoleAccountRequestResult() == live::Result::RUNNING; frame++) {
                static_cast<void>(rig.Frame());
                events += TakeEvents();
            }
            return events;
        };
        size_t gatewayDatagrams = rig.world.gateway.exchanges.size();
        CheckResult("a console account request starts", live::StartConsoleAccountRequest(), live::Result::SUCCESS);
        CheckResult("it runs", live::GetConsoleAccountRequestResult(), live::Result::RUNNING);
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        CheckResult("no sign-in while it runs", rig.Start(options), live::Result::BUSY);
        CheckResult("no profile request while it runs", live::StartCheckGamertag("NewPlayer"), live::Result::BUSY);
        CheckResult("no second one", live::StartConsoleAccountRequest(), live::Result::BUSY);
        std::string events = Settle();
        CheckResult("the stored account is the service's", live::GetConsoleAccountRequestResult(), live::Result::SUCCESS);
        Check("with its own event, and no profile request's",
              events, std::to_string(static_cast<int>(live::EventKind::CONSOLE_ACCOUNT_REQUEST_DONE)) + ":" + live::DescribeResult(live::Result::SUCCESS));
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("it was already: nothing turned from, nothing made, one request and no gateway",
              !diagnostics.machineAccountRecoveryTried && !diagnostics.machineAccountCreated && diagnostics.ticketDatagramsSent == 1 &&
                  diagnostics.gatewayDatagramsSent == 0 && rig.world.gateway.exchanges.size() == gatewayDatagrams);
        Check("the C API reads the same result", xodk_live_get_console_account_request_result() == XODK_LIVE_SUCCESS);
        // On a console set up for another service the request gets the console a new account.
        keys::AccountRecord foreign = MakeAccount(0xFA00000000000077, "SN.123456789012", "XBOX.COM", 0x77);
        foreign.domain = {};
        std::memcpy(foreign.domain.data(), "insignia.live", 13);
        Check("another service's machine account replaces the console's",
              keys::SaveMachineAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, foreign) == keys::Result::SUCCESS);
        CheckResult("the kept copies are removed, as on a console that never was at this service", live::ClearKeptMachineAccounts(), live::Result::SUCCESS);
        rig.world.servers.shiftedErrorForClient = "SN.123456789012@insignia.live";
        rig.world.servers.shiftedErrorCount = 1000;
        rig.world.servers.newAccount = MakeAccount(0xFA00000000001234, "SN.123456789012", "XBOX.COM", 0x90);
        CheckResult("a second request starts", xodk_live_start_console_account_request() == XODK_LIVE_SUCCESS ? live::Result::SUCCESS : live::Result::FAILED,
                    live::Result::SUCCESS);
        static_cast<void>(Settle());
        CheckResult("the service gave the console an account", live::GetConsoleAccountRequestResult(), live::Result::SUCCESS);
        live::ConsoleAccount account{};
        Check("which is stored, and the diagnostics say that it is new",
              live::GetDiagnostics().machineAccountCreated && live::GetConsoleAccount(&account) == live::Result::SUCCESS &&
                  std::string(account.domain.data()) == "xbox.com");
        // A service that gives none, and a cancelled request.
        Check("the other service's account is put back",
              keys::SaveMachineAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, foreign) == keys::Result::SUCCESS);
        CheckResult("the kept copies are removed again", live::ClearKeptMachineAccounts(), live::Result::SUCCESS);
        rig.world.servers.principals.erase(SERIAL_NUMBER);
        CheckResult("a third request starts", live::StartConsoleAccountRequest(), live::Result::SUCCESS);
        static_cast<void>(Settle());
        CheckResult("the service gives this console no account", live::GetConsoleAccountRequestResult(), live::Result::CONSOLE_NOT_REGISTERED);
        CheckResult("a fourth request starts", live::StartConsoleAccountRequest(), live::Result::SUCCESS);
        static_cast<void>(rig.Frame());
        live::CancelConsoleAccountRequest();
        CheckResult("a cancelled request says so", live::GetConsoleAccountRequestResult(), live::Result::CANCELLED);
        static_cast<void>(TakeEvents());
        CheckResult("and a sign-in can start after it", rig.Start(options), live::Result::SUCCESS);
    }
    // A service that answers the console's machine account and its request for a new one with a policy refusal the
    // sign-in trusts is there and refuses the console: never "not reachable".
    {
        Rig rig;
        rig.world.servers.errorCode = 12;
        rig.world.servers.errorCount = 2;
        CheckResult("a console account request starts at a service that refuses the console by policy", live::StartConsoleAccountRequest(),
                    live::Result::SUCCESS);
        for (int frame = 0; frame < 3000 && live::GetConsoleAccountRequestResult() == live::Result::RUNNING; frame++)
            static_cast<void>(rig.Frame());
        CheckResult("the service gives this console no account", live::GetConsoleAccountRequestResult(), live::Result::CONSOLE_NOT_REGISTERED);
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("after two datagrams, with the error's code", diagnostics.ticketDatagramsSent == 2 && diagnostics.ticketServerError == 12 &&
                                                                diagnostics.detailCode == 0x80151906);
        static_cast<void>(TakeEvents());
    }
    // A machine account a service gave the console by other means is written into the store, the displaced one kept,
    // and a console account request then proves it.
    {
        Rig rig;
        const keys::ConsoleKey hardDiskKey = rig.world.console.identity.hardDiskKey;
        keys::AccountRecord foreign = MakeAccount(0xFA00000000000077, "SN.123456789012", "XBOX.COM", 0x77);
        foreign.domain = {};
        std::memcpy(foreign.domain.data(), "insignia.live", 13);
        Check("another service's machine account is in the console's store",
              keys::SaveMachineAccount(rig.world.console, "", hardDiskKey, foreign) == keys::Result::SUCCESS);
        live::NewConsoleAccount given{};
        given.id = 0xFA00000000001234;
        given.name = "SN.123456789012";
        given.domain = "xbox.com";
        given.realm = "XBOX.COM";
        const keys::AccountRecord own = MakeAccount(0xFA00000000001234, "SN.123456789012", "XBOX.COM", 0x90);
        std::memcpy(given.key.data(), own.key.data(), given.key.size());
        CheckResult("the service's account is stored", live::StoreConsoleAccount(given), live::Result::SUCCESS);
        live::ConsoleAccount account{};
        Check("the console's store holds it", live::GetConsoleAccount(&account) == live::Result::SUCCESS &&
                                                  std::string(account.name.data()) + "@" + account.domain.data() == "SN.123456789012@xbox.com");
        std::array<keys::AccountRecord, ticket_cache::MACHINE_ACCOUNT_SLOTS> copies;
        Check("the displaced account is kept without a service",
              ticket_cache::ListUnassignedMachineAccounts(rig.world.tickets, hardDiskKey, copies) == 1 &&
                  std::string(copies[0].domain.data()) == "insignia.live");
        CheckResult("a console account request starts", live::StartConsoleAccountRequest(), live::Result::SUCCESS);
        for (int frame = 0; frame < 3000 && live::GetConsoleAccountRequestResult() == live::Result::RUNNING; frame++)
            static_cast<void>(rig.Frame());
        CheckResult("the service takes the stored account", live::GetConsoleAccountRequestResult(), live::Result::SUCCESS);
        Check("which was right as stored", !live::GetDiagnostics().machineAccountRecoveryTried);
        static_cast<void>(TakeEvents());
        live::NewConsoleAccount bad = given;
        bad.id = 0;
        CheckResult("an id of 0", live::StoreConsoleAccount(bad), live::Result::INVALID_ARGUMENT);
        bad = given;
        bad.key = {};
        CheckResult("a key of zeros", live::StoreConsoleAccount(bad), live::Result::INVALID_ARGUMENT);
        bad = given;
        bad.name = "SN.1234567890123";
        CheckResult("a name of 16 characters", live::StoreConsoleAccount(bad), live::Result::INVALID_ARGUMENT);
        bad = given;
        bad.realm = "";
        CheckResult("no realm", live::StoreConsoleAccount(bad), live::Result::INVALID_ARGUMENT);
        xodk_live_new_console_account fromC{};
        fromC.id = given.id;
        fromC.name = "SN.123456789012";
        fromC.domain = "xbox.com";
        fromC.realm = "XBOX.COM";
        std::memcpy(fromC.key, own.key.data(), sizeof(fromC.key));
        Check("the C API stores the same, and refuses a missing text",
              xodk_live_store_console_account(&fromC) == XODK_LIVE_SUCCESS && xodk_live_store_console_account(nullptr) == XODK_LIVE_INVALID_ARGUMENT);
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        CheckResult("a sign-in starts", rig.Start(options), live::Result::SUCCESS);
        CheckResult("no account is stored while it runs", live::StoreConsoleAccount(given), live::Result::BUSY);
    }
    // A console whose clock is an hour behind: the sign-in sets it from the service's answer and says so only to who looks.
    {
        Rig rig;
        rig.world.environment.systemTime -= 3600ULL * 10'000'000;
        static_cast<void>(rig.SignInFirst());
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("a sign-in with a clock an hour behind succeeds", live::GetSignInState() == live::SignInState::SIGNED_IN);
        Check("the diagnostics say that the clock was set, and by how much",
              diagnostics.clockCorrected && diagnostics.clockSkewErrors == 1 && diagnostics.clockSkewSeconds <= -3599 &&
                  diagnostics.clockSkewSeconds >= -3601);
        Check("without a line in the log", logLines.size(), 0);
        xodk_live_diagnostics fromC;
        xodk_live_get_diagnostics(&fromC);
        Check("and the C API says the same", fromC.clock_corrected && fromC.clock_skew_errors == 1 &&
                                                 fromC.clock_skew_seconds == diagnostics.clockSkewSeconds);
    }
    {
        Rig rig;
        rig.world.environment.systemTime += 2 * 3600ULL * 10'000'000;
        live::SetLogLevel(live::LogLevel::STATES);
        static_cast<void>(rig.SignInFirst());
        Check("at the STATES level the correction has a line",
              live::GetSignInState() == live::SignInState::SIGNED_IN && std::ranges::any_of(logLines, [](const std::string &line) {
                  return line.starts_with("live: console clock was +") && line.ends_with(" s off; set from the service");
              }));
    }
    // A service that keeps refusing the time, and one whose answer carries no time: a result of its own and one line.
    {
        Rig rig;
        rig.world.servers.errorCode = kerberos::ERROR_CLOCK_SKEW;
        rig.world.servers.errorCount = 100;
        static_cast<void>(rig.SignInFirst());
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("a service that keeps refusing the console's time", DescribeEnd(), WantedEnd(live::Result::CLOCK_SKEW));
        Check("three answers in the diagnostics", diagnostics.clockSkewErrors == 3 && diagnostics.clockCorrected && diagnostics.ticketServerError == 37);
        Check("one line whatever the level", logLines.size() == 1 && logLines[0].starts_with("live: the service refuses the console's date and time"));
    }
    {
        Rig rig;
        rig.world.environment.systemTime -= 3600ULL * 10'000'000;
        rig.world.servers.errorTimeIsZero = true;
        uint64_t before = rig.world.environment.systemTime;
        static_cast<void>(rig.SignInFirst());
        live::Diagnostics diagnostics = live::GetDiagnostics();
        Check("an answer with a time of zero", DescribeEnd(), WantedEnd(live::Result::CLOCK_SKEW));
        Check("the clock was not set", rig.world.environment.timesSet == 0 && rig.world.environment.systemTime - before < 600'000'000 &&
                                           !diagnostics.clockCorrected && diagnostics.clockSkewErrors == 1 && diagnostics.clockSkewSeconds == 0);
        Check("one line whatever the level", logLines.size() == 1 && logLines[0].ends_with("service time not usable"));
    }
    // A profile request on a console with a wrong clock: corrected on its own sign-in, or ended with the same result.
    {
        Rig rig;
        AccountsService service(&rig);
        rig.world.environment.systemTime += 3600ULL * 10'000'000;
        service.body = {std::byte{2}, std::byte{0}, std::byte{4}, std::byte{'N'}, std::byte{'e'}, std::byte{'w'}, std::byte{'1'},
                        std::byte{4}, std::byte{'N'}, std::byte{'e'}, std::byte{'w'}, std::byte{'2'}};
        CheckResult("a gamertag check starts with a clock an hour ahead", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        CheckResult("it ends well", live::GetProfileRequestResult(), live::Result::SUCCESS);
        Check("and the clock was set", rig.world.environment.timesSet == 1 && live::GetDiagnostics().clockCorrected && logLines.empty());
    }
    {
        Rig rig;
        AccountsService service(&rig);
        rig.world.servers.errorCode = kerberos::ERROR_CLOCK_SKEW;
        rig.world.servers.errorCount = 100;
        CheckResult("a gamertag check starts against a service that refuses the time", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        std::string events = SettleProfileRequest(&rig);
        CheckResult("it ends with the clock's result", live::GetProfileRequestResult(), live::Result::CLOCK_SKEW);
        Check("with one event, one line and no request to the service",
              events == PROFILE_EVENT + live::DescribeResult(live::Result::CLOCK_SKEW) && logLines.size() == 1 && service.seen.empty());
    }
    // Every end of a profile request tells the gateway that the console leaves, once, so that no request leaves its
    // association behind: an answered one, a refused one and one cancelled while its reply is awaited.
    {
        Rig rig;
        AccountsService service(&rig);
        auto CountAllDeletes = [&rig]() {
            return CountDeletes(rig.world.gateway) + CountDeletes(rig.world.secondGateway);
        };
        auto IsAnyOpen = [&rig]() {
            return rig.world.gateway.hasAssociation || rig.world.secondGateway.hasAssociation;
        };
        service.body = {std::byte{1}, std::byte{0}, std::byte{4}, std::byte{'N'}, std::byte{'e'}, std::byte{'w'}, std::byte{'1'}};
        CheckResult("a gamertag check starts", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        rig.Run(Milliseconds(300));
        Check("an answered request tells the gateway once", live::GetProfileRequestResult() == live::Result::SUCCESS && CountAllDeletes() == 1 &&
                                                                !IsAnyOpen());
        service.hasCode = true;
        service.code = 0x80154012;
        service.body.assign(1, std::byte{0});
        CheckResult("a second check starts right after", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        rig.Run(Milliseconds(300));
        Check("a refused request tells the gateway once", live::GetProfileRequestResult() == live::Result::SERVICE_FAILED && CountAllDeletes() == 2 &&
                                                              !IsAnyOpen());
        service.hasCode = false;
        service.holdsReply = true;
        size_t requests = service.seen.size();
        CheckResult("a third check starts right after", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        for (int frame = 0; frame < 3000 && service.seen.size() == requests; frame++)
            static_cast<void>(rig.Frame());
        Check("its request reached the service over an association of its own", service.seen.size() == requests + 1 && IsAnyOpen());
        live::CancelProfileRequest();
        rig.Run(Milliseconds(300));
        Check("a cancelled request tells the gateway once", live::GetProfileRequestResult() == live::Result::CANCELLED && CountAllDeletes() == 3 &&
                                                                !IsAnyOpen());
        rig.Run(Milliseconds(30000));
        Check("and nothing follows: three requests, three messages, no association left", CountAllDeletes() == 3 && !IsAnyOpen());
        // A request cancelled before any association was established sends nothing.
        service.holdsReply = false;
        CheckResult("a fourth check starts", live::StartCheckGamertag("NewPlayer"), live::Result::SUCCESS);
        live::CancelProfileRequest();
        rig.Run(Milliseconds(1000));
        Check("a request cancelled before its association sends no message", CountAllDeletes() == 3 && !IsAnyOpen());
        static_cast<void>(TakeEvents());
    }
    // A refused recovery, a successful one and a sign-in: each code belongs to its own operation.
    {
        Rig rig;
        AccountsService service(&rig);
        keys::AccountRecord renewed = rig.first;
        renewed.key = MakeArray<16>(0x58);
        service.AnswerAccount(renewed);
        live::ProfileRecovery recovery;
        recovery.gamertag = rig.first.gamertag.data();
        service.hasCode = true;
        service.code = 0x80151009;
        CheckResult("a recovery the service refuses starts", live::StartRecoverProfile(recovery), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        Check("it ends with the service's code, which is not the sign-in's",
              std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " + Hex(live::GetProfileServiceCode()) + " " +
                  Hex(live::GetServiceCode()),
              std::string(live::DescribeResult(live::Result::SERVICE_FAILED)) + " 0x80151009 0x00000000");
        service.hasCode = false;
        CheckResult("the next recovery starts", live::StartRecoverProfile(recovery), live::Result::SUCCESS);
        Check("and has no code of the one before", Hex(live::GetProfileServiceCode()), "0x00000000");
        static_cast<void>(SettleProfileRequest(&rig));
        Check("it succeeds without a code", std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " + Hex(live::GetProfileServiceCode()),
              std::string(live::DescribeResult(live::Result::SUCCESS)) + " 0x00000000");
        rig.world.servers.principals[ClientNameOf(renewed)] = simulated::Principal{renewed.key, renewed.gamertag.data()};
        static_cast<void>(TakeEvents());
        CheckState("the recovered profile signs in", rig.SignInFirst(), SignInState::SIGNED_IN);
        Check("with the service code 0", Hex(live::GetServiceCode()) + " " + Hex(live::GetProfileServiceCode()), "0x00000000 0x00000000");
        live::SignOut();
        rig.Run(Milliseconds(500));

        // A creation without a gamertag is a request the service may answer with a code: it is sent as given, and an
        // account in answer to it is no profile.
        live::NewProfile registration;
        registration.email = "person@example.com";
        service.hasCode = true;
        service.code = 0x80154022;
        static_cast<void>(TakeEvents());
        rig.world.servers.ticketGrantingRequests = 0;
        size_t registrations = service.seen.size();
        CheckResult("a creation without a gamertag starts", live::StartCreateProfile(registration), live::Result::SUCCESS);
        std::string registrationEvents = SettleProfileRequest(&rig);
        Check("the service's code is its end", std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " +
                                                   Hex(live::GetProfileServiceCode()) + " " + registrationEvents,
              std::string(live::DescribeResult(live::Result::SERVICE_FAILED)) + " 0x80154022 " + PROFILE_EVENT +
                  live::DescribeResult(live::Result::SERVICE_FAILED));
        // The fixed part, the empty gamertag, thirteen empty strings, the address, four empty strings.
        Bytes registrationBody(0x22 + 2 * 14, std::byte{0});
        registrationBody[0] = std::byte{0x34};
        registrationBody[1] = std::byte{0x12};
        registrationBody[7] = std::byte{0xFA};
        registrationBody[0x17] = std::byte{3};
        Bytes address = MakeCountedText("person@example.com");
        registrationBody.insert(registrationBody.end(), address.begin(), address.end());
        registrationBody.resize(registrationBody.size() + 2 * 4, std::byte{0});
        Check("the request went out as given, its gamertag empty",
              service.seen.size() == registrations + 1 && Dump(service.seen.back().body) == Dump(registrationBody));
        service.hasCode = false;
        service.AnswerAccount(MakeAccount(0x0009000000000DF7, "", "PASSPORT.NET", 0x4A));
        int registrationWrites = rig.world.console.sectorWrites;
        std::string usersBefore = ListStoredUsers();
        rig.world.servers.ticketGrantingRequests = 0;
        CheckResult("a second creation without a gamertag starts", live::StartCreateProfile(registration), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        live::StoredUser unnamed{};
        Check("an account in answer to it is not understood, and nothing is stored",
              live::GetProfileRequestResult() == live::Result::INVALID_REPLY && Hex(live::GetProfileServiceCode()) == "0x80004005" &&
                  !live::GetNewProfile(&unnamed) && rig.world.console.sectorWrites == registrationWrites && ListStoredUsers() == usersBefore);
        static_cast<void>(TakeEvents());

        // The console's last free slot is taken between the start and the reply: the account is at the service and
        // not on the console, which is not the refusal of a start on a full console.
        keys::AccountRecord late = MakeAccount(0x0009000000000DF5, "Late", "PASSPORT.NET", 0x49);
        service.AnswerAccount(late);
        live::NewProfile lateProfile;
        lateProfile.gamertag = "Late";
        static_cast<void>(TakeEvents());
        rig.world.servers.ticketGrantingRequests = 0;
        size_t asked = service.seen.size();
        CheckResult("a creation starts with slots free", live::StartCreateProfile(lateProfile), live::Result::SUCCESS);
        FillAccountSlots(&rig);
        std::string lateEvents = SettleProfileRequest(&rig);
        Check("with no slot left at the reply the account is not stored",
              std::string(live::DescribeResult(live::GetProfileRequestResult())) + " " + lateEvents,
              std::string(live::DescribeResult(live::Result::STORAGE_FAILED)) + " " + PROFILE_EVENT + live::DescribeResult(live::Result::STORAGE_FAILED));
        live::StoredUser none{};
        Check("the service was asked, and no profile is given", service.seen.size() == asked + 1 && !live::GetNewProfile(&none));
        CheckResult("the next creation is refused at its start", live::StartCreateProfile(lateProfile), live::Result::NO_FREE_SLOT);
        Check("which sent nothing", service.seen.size(), asked + 1);
        service.hasCode = true;
        service.code = 0x80154022;
        rig.world.servers.ticketGrantingRequests = 0;
        CheckResult("a creation without a gamertag starts on the full console", live::StartCreateProfile(registration), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        Check("and ends with the service's code", live::GetProfileRequestResult() == live::Result::SERVICE_FAILED &&
                                                      Hex(live::GetProfileServiceCode()) == "0x80154022");
        service.hasCode = false;
        static_cast<void>(TakeEvents());

        // A recovery on the full console: refused for a gamertag it does not hold, started for one it holds, whatever
        // the letters' case, and stored in that profile's slot; a reply that names another user is not stored.
        live::ProfileRecovery fullRecovery;
        fullRecovery.gamertag = "Stranger";
        CheckResult("a recovery of a gamertag the full console does not hold", live::StartRecoverProfile(fullRecovery), live::Result::NO_FREE_SLOT);
        std::string held = rig.first.gamertag.data();
        std::string otherCase = held;
        for (char &character : otherCase)
            character = static_cast<char>(character >= 'a' && character <= 'z' ? character - 'a' + 'A' : character);
        Check("the held gamertag has letters whose case differs", otherCase != held);
        keys::AccountRecord again = rig.first;
        again.key = MakeArray<16>(0x5A);
        service.AnswerAccount(again);
        fullRecovery.gamertag = otherCase;
        rig.world.servers.ticketGrantingRequests = 0;
        CheckResult("a recovery of a gamertag the full console holds starts", live::StartRecoverProfile(fullRecovery), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        CheckResult("and succeeds", live::GetProfileRequestResult(), live::Result::SUCCESS);
        keys::AccountRecord replaced;
        Check("the profile is replaced in its slot, with the new key and the gamertag as typed",
              keys::FindUserAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, rig.first.userId, &replaced) == 0u &&
                  replaced.key == again.key && otherCase == replaced.gamertag.data());
        keys::AccountRecord other = MakeAccount(0x0009000000000DF6, otherCase, "PASSPORT.NET", 0x5B);
        service.AnswerAccount(other);
        rig.world.servers.ticketGrantingRequests = 0;
        CheckResult("a recovery starts whose reply names another user", live::StartRecoverProfile(fullRecovery), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        CheckResult("a user the full console does not hold is not stored", live::GetProfileRequestResult(), live::Result::STORAGE_FAILED);
        Check("and the held profile is as it was",
              keys::FindUserAccount(rig.world.console, "", rig.world.console.identity.hardDiskKey, rig.first.userId, &replaced) == 0u &&
                  replaced.key == again.key && !live::GetNewProfile(&none));
        static_cast<void>(TakeEvents());
        // The later checks sign the first user in with its first key and gamertag again.
        service.AnswerAccount(renewed);
        fullRecovery.gamertag = held;
        rig.world.servers.ticketGrantingRequests = 0;
        CheckResult("the first profile is recovered as it was", live::StartRecoverProfile(fullRecovery), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        static_cast<void>(TakeEvents());
        CheckResult("a profile is deleted for room", live::DeleteStoredUser(rig.second.userId), live::Result::SUCCESS);

        // A sign-in's own failure code is gone when the next sign-in starts, and a profile request leaves it alone.
        rig.world.servers.overallResult = 0x80150123;
        rig.world.servers.ticketGrantingRequests = 0;
        static_cast<void>(live::ClearKeptTickets());
        static_cast<void>(rig.SignInFirst());
        Check("a sign-in the service refuses keeps its code", Hex(live::GetServiceCode()), "0x80150123");
        rig.world.servers.overallResult = 0;
        static_cast<void>(TakeEvents());
        service.hasCode = true;
        service.code = 0x80154002;
        rig.world.servers.ticketGrantingRequests = 0;
        CheckResult("a recovery starts after it", live::StartRecoverProfile(recovery), live::Result::SUCCESS);
        static_cast<void>(SettleProfileRequest(&rig));
        Check("a profile request's code and the sign-in's stand side by side", Hex(live::GetProfileServiceCode()) + " " + Hex(live::GetServiceCode()),
              "0x80154002 0x80150123");
        static_cast<void>(TakeEvents());
        rig.world.servers.ticketGrantingRequests = 0;
        CheckState("the next sign-in succeeds", rig.SignInFirst(), SignInState::SIGNED_IN);
        Check("and starts without the earlier sign-in's code", Hex(live::GetServiceCode()), "0x00000000");
        live::SignOut();
    }
}

// The account of a creation's reply becomes a profile of the console: stored in the first free slot with the gamertag
// as typed, the pass code and a stamp of the console's time, listed among the stored users, and good for a sign-in
// with the key the service issued. A recovered account replaces the one the console holds, and the kept tickets go.
void TestStoredProfile()
{
    Rig rig;
    const keys::ConsoleKey &hardDiskKey = rig.world.console.identity.hardDiskKey;
    keys::AccountRecord issued = MakeAccount(0x0009000000000DEF, "nEw pLaYeR", "PASSPORT.NET", 0x44);
    accounts::AccountReply reply;
    reply.userId = issued.userId;
    reply.key = issued.key;
    reply.domain = issued.domain;
    reply.realm = issued.realm;
    live::StoredUser stored{};
    CheckResult("the reply's account is stored",
                live::StoreProfile(reply, "nEw pLaYeR", STORED_PASSCODE, MakeArray<keys::CIPHER_VECTOR_BYTES>(0xA1), false, &stored),
                live::Result::SUCCESS);
    Check("the stored profile: id, gamertag as typed, pass code asked for",
          stored.id == issued.userId && std::string(stored.gamertag.data()) == "nEw pLaYeR" && stored.requiresPasscode);
    Check("it is listed among the stored users, in slot order",
          ListStoredUsers(), std::string(rig.first.gamertag.data()) + ", nEw pLaYeR, " + rig.second.gamertag.data() + ", " + rig.locked.gamertag.data());
    live::StoredUserDetails details{};
    CheckResult("its details", live::GetStoredUserDetails(issued.userId, &details), live::Result::SUCCESS);
    Check("the first free slot, the reply's domain and realm", details.slot == 1 && std::string(details.domain.data()) == "xbox.com" &&
                                                                   std::string(details.realm.data()) == "PASSPORT.NET");
    Check("its pass code is the caller's", live::CheckPasscode(issued.userId, PASSCODE));
    keys::AccountRecord record;
    Check("the record verifies in slot 1", keys::FindUserAccount(rig.world.console, "", hardDiskKey, issued.userId, &record) == 1u);
    Check("with the key the service issued", record.key == issued.key);
    // START_TIME less the stamps' first moment, in 2-second steps.
    Check("and a stamp of the console's time", record.stamp == static_cast<uint32_t>((START_TIME - 0x01BF5C72FEFB6A60) / 20'000'000));
    Check("the other accounts are as they were", live::CheckPasscode(rig.locked.userId, PASSCODE) &&
                                                     keys::FindUserAccount(rig.world.console, "", hardDiskKey, rig.second.userId, &record) == 2u);

    // The stored profile signs in with its pass code.
    rig.world.servers.principals[ClientNameOf(issued)] = simulated::Principal{issued.key, issued.gamertag.data()};
    rig.service.users[issued.userId] = simulated::ServiceUser{};
    live::SignInOptions options;
    options.players[0].user = issued.userId;
    CheckResult("the new profile does not sign in without its pass code", rig.Start(options), live::Result::WRONG_PASSCODE);
    options.players[0].passcode = PASSCODE;
    CheckResult("its sign-in starts", rig.Start(options), live::Result::SUCCESS);
    CheckState("and completes", rig.Settle(), SignInState::SIGNED_IN);
    Check("as the user the service issued", live::GetUser(0).id == issued.userId && std::string(live::GetUser(0).gamertag.data()) == "nEw pLaYeR");
    live::SignOut();
    rig.Run(Milliseconds(500));
    Check("the sign-in kept tickets", !rig.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());

    // A recovery of an account the console holds: the same slot, the new key, no pass code, a later stamp, and no
    // kept ticket.
    rig.world.Advance(Milliseconds(60000));
    reply.key = MakeArray<16>(0x55);
    CheckResult("a recovered account is stored",
                live::StoreProfile(reply, "New Player", std::nullopt, MakeArray<keys::CIPHER_VECTOR_BYTES>(0xB1), true, &stored), live::Result::SUCCESS);
    Check("the recovered profile asks for no pass code", stored.id == issued.userId && !stored.requiresPasscode);
    keys::AccountRecord recovered;
    Check("it replaces the account in its slot", keys::FindUserAccount(rig.world.console, "", hardDiskKey, issued.userId, &recovered) == 1u);
    Check("with the new key, the gamertag as typed now and a later stamp",
          recovered.key == reply.key && std::string(recovered.gamertag.data()) == "New Player" && recovered.stamp > record.stamp + 20);
    Check("four users are stored", ListStoredUsers().find("New Player") != std::string::npos && ListStoredUsers().find("nEw pLaYeR") == std::string::npos);
    std::vector<std::byte> serviceTickets = rig.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET);
    bool changed = true;
    Check("no service ticket is kept after a recovery",
          ticket_cache::DeleteCacheEntries(ticket_cache::CacheKind::SERVICE_TICKET, hardDiskKey, serviceTickets, &changed) == ticket_cache::Result::SUCCESS &&
              !changed);

    // What cannot be stored.
    reply.userId = 0x0009000000000DF0;
    CheckResult("a gamertag of 16 bytes is not stored",
                live::StoreProfile(reply, "1234567890123456", std::nullopt, MakeArray<keys::CIPHER_VECTOR_BYTES>(0xC1), false, &stored),
                live::Result::INVALID_ARGUMENT);
    Check("and gives no profile", stored.id == 0);
    rig.world.console.writeFails = true;
    CheckResult("a disk that refuses the write", live::StoreProfile(reply, "Another", std::nullopt, MakeArray<keys::CIPHER_VECTOR_BYTES>(0xC1), false, &stored),
                live::Result::STORAGE_FAILED);
    rig.world.console.writeFails = false;
    Check("leaves the users as they were", ListStoredUsers().find("Another") == std::string::npos);
    FillAccountSlots(&rig);
    CheckResult("a full console stores no further account",
                live::StoreProfile(reply, "Another", std::nullopt, MakeArray<keys::CIPHER_VECTOR_BYTES>(0xC1), false, &stored),
                live::Result::STORAGE_FAILED);
    reply.userId = issued.userId;
    CheckResult("a full console still takes a recovery of an account it holds",
                live::StoreProfile(reply, "New Player", std::nullopt, MakeArray<keys::CIPHER_VECTOR_BYTES>(0xD1), true, &stored), live::Result::SUCCESS);
}

// --- Players

// The accounts on the console and their pass codes: a user with a pass code signs in only with its four inputs.
void TestPasscode()
{
    Rig rig;
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    Check("the accounts on the console", count, 3);
    std::string list;
    for (size_t index = 0; index < count; index++)
        list += FormatUserId(stored[index].id) + " " + stored[index].gamertag.data() + (stored[index].requiresPasscode ? " (pass code) " : " ");
    Check("in the order of the disk's slots", list, "0009000000000002 Player One 0009000012345678 Second 0009000000000ABC Locked (pass code) ");
    Check("as many as the title has room for", live::GetStoredUsers(std::span(stored).first(2)), 2);
    Check("none into no room", live::GetStoredUsers({}), 0);

    std::array<live::PasscodeInput, live::PASSCODE_INPUTS> wrong = PASSCODE;
    std::swap(wrong[0], wrong[1]);
    Check("the pass code checks", live::CheckPasscode(rig.locked.userId, PASSCODE));
    Check("its inputs in another order do not", !live::CheckPasscode(rig.locked.userId, wrong));
    Check("a user without a pass code checks with any inputs", live::CheckPasscode(rig.first.userId, wrong));
    Check("a user that is not stored does not", !live::CheckPasscode(0x0009000000000999, PASSCODE));

    live::SignInOptions options;
    options.players[0].user = rig.locked.userId;
    CheckResult("a sign-in without the pass code", rig.Start(options), live::Result::WRONG_PASSCODE);
    options.players[0].passcode = wrong;
    CheckResult("a sign-in with another pass code", rig.Start(options), live::Result::WRONG_PASSCODE);
    rig.world.RunService();
    Check("starts nothing", live::GetSignInState() == SignInState::SIGNED_OUT && rig.world.network.history.empty() && TakeEvents().empty());
    options.players[0].passcode = PASSCODE;
    CheckResult("a sign-in with the pass code", rig.Start(options), live::Result::SUCCESS);
    CheckState("signs the user in", rig.Settle(), SignInState::SIGNED_IN);
    Check("the user of port 0", std::string(live::GetUser(0).gamertag.data()), "Locked");

    // A refused sign-in leaves the one that stands alone.
    options.players[0].passcode = wrong;
    CheckResult("a sign-in with another pass code over one that stands", rig.Start(options), live::Result::WRONG_PASSCODE);
    CheckState("leaves it standing", live::GetSignInState(), SignInState::SIGNED_IN);
    live::SignInOptions other;
    other.players[0].user = rig.first.userId;
    other.players[1].user = rig.locked.userId;
    other.players[1].passcode = PASSCODE;
    other.players[0].passcode = wrong;
    CheckResult("a user without a pass code signs in whatever inputs come with it", rig.Start(other), live::Result::SUCCESS);
    CheckState("beside the user with one", rig.Settle(), SignInState::SIGNED_IN);
}

// Which players can be signed in together.
void TestPlayers()
{
    Rig rig;
    int opened = openCount;
    live::SignInOptions nobody;
    CheckResult("no player", rig.Start(nobody), live::Result::INVALID_ARGUMENT);
    live::SignInOptions twice;
    twice.players[0].user = rig.first.userId;
    twice.players[3].user = rig.first.userId;
    CheckResult("one user on two ports", rig.Start(twice), live::Result::INVALID_ARGUMENT);
    live::SignInOptions unknown;
    unknown.players[0].user = 0x0009000000000999;
    CheckResult("a user that is not stored on the console", rig.Start(unknown), live::Result::NO_ACCOUNT);
    live::SignInOptions guestAlone;
    guestAlone.players[1].guestOfPort = 0;
    CheckResult("a guest of an empty port", rig.Start(guestAlone), live::Result::INVALID_ARGUMENT);
    live::SignInOptions guestOfItself;
    guestOfItself.players[0].user = rig.first.userId;
    guestOfItself.players[1].guestOfPort = 1;
    CheckResult("a guest of its own port", rig.Start(guestOfItself), live::Result::INVALID_ARGUMENT);
    live::SignInOptions guestOfGuest;
    guestOfGuest.players[0].user = rig.first.userId;
    guestOfGuest.players[1].guestOfPort = 0;
    guestOfGuest.players[2].guestOfPort = 1;
    CheckResult("a guest of a guest", rig.Start(guestOfGuest), live::Result::INVALID_ARGUMENT);
    live::SignInOptions namedGuest;
    namedGuest.players[0].user = rig.first.userId;
    namedGuest.players[1].user = rig.second.userId;
    namedGuest.players[1].guestOfPort = 0;
    CheckResult("a guest that names a user", rig.Start(namedGuest), live::Result::INVALID_ARGUMENT);
    for (int port : {-1, 4, 7}) {
        live::SignInOptions outside;
        outside.players[0].user = rig.first.userId;
        outside.players[1].guestOfPort = port;
        CheckResult("a guest of port " + std::to_string(port), rig.Start(outside), live::Result::INVALID_ARGUMENT);
    }
    rig.world.RunService();
    Check("none of them starts anything", live::GetSignInState() == SignInState::SIGNED_OUT && rig.world.network.history.empty() && TakeEvents().empty() &&
                                              openCount == opened);
}

// A dashboard names another title to the service than its own: the sign-in and the console account request carry its
// numbers, and the running title's come back with none.
void TestServiceTitle()
{
    Rig rig;
    World &world = rig.world;
    const live::ServiceTitle other{0x58550007, 0x00010002, 0x7FFFFFFF};
    live::SetServiceTitle(other);
    world.servers.titleId = other.id;
    world.servers.titleVersion = other.version;
    CheckState("a sign-in under another title", rig.SignInFirst(), SignInState::SIGNED_IN);
    const simulated::SeenRequest request = world.servers.seen.back();
    Check("the service is told its ID, version and regions",
          request.versionValid && request.services.titleId == other.id && request.services.titleVersion == other.version &&
              request.services.gameRegion == other.regions);
    Check("and so is the presence service", rig.service.seen.back().titleId == other.id);
    live::SignOut();
    rig.Run(Milliseconds(300));
    CheckResult("a console account request under it", live::StartConsoleAccountRequest(), live::Result::SUCCESS);
    for (int step = 0; step < 100 && live::GetConsoleAccountRequestResult() == live::Result::RUNNING; step++)
        rig.Run(Milliseconds(100));
    CheckResult("ends well", live::GetConsoleAccountRequestResult(), live::Result::SUCCESS);
    Check("and names it too", world.servers.seen.back().versionValid);

    const xodk_live_service_title fromC{0x58550008, 9, 1};
    xodk_live_set_service_title(&fromC);
    world.servers.titleId = fromC.id;
    world.servers.titleVersion = fromC.version;
    CheckState("a sign-in under a title set through the C API", rig.SignInFirst(), SignInState::SIGNED_IN);
    Check("names that one", world.servers.seen.back().services.titleId == fromC.id && world.servers.seen.back().services.gameRegion == 1);
    live::SignOut();
    rig.Run(Milliseconds(300));
    xodk_live_set_service_title(nullptr);
    world.servers.titleId = TITLE_ID;
    world.servers.titleVersion = world.console.title.titleVersion;
    CheckState("a sign-in with none set", rig.SignInFirst(), SignInState::SIGNED_IN);
    Check("names the running title", world.servers.seen.back().services.titleId == TITLE_ID && world.servers.seen.back().versionValid);
}

// Guests sign in by the port of their user: each is that user's account with a guest number, without voice or
// purchases, unknown to the presence service, and its state cannot be set.
void TestGuests()
{
    Rig rig;
    live::SignInOptions options;
    options.players[0].guestOfPort = 1;
    options.players[1].user = rig.second.userId;
    options.players[2].user = rig.first.userId;
    options.players[3].guestOfPort = 1;
    CheckResult("two users and two guests of one of them", rig.Start(options), live::Result::SUCCESS);
    CheckState("sign in", rig.Settle(), SignInState::SIGNED_IN);
    live::SignedInUser firstGuest = live::GetUser(0);
    live::SignedInUser sponsor = live::GetUser(1);
    live::SignedInUser other = live::GetUser(2);
    live::SignedInUser secondGuest = live::GetUser(3);
    Check("the user on port 1", sponsor.id == rig.second.userId && sponsor.guestNumber == 0 && sponsor.mayUseVoice && sponsor.mayPurchase);
    Check("its first guest, on port 0",
          firstGuest.id == rig.second.userId && firstGuest.guestNumber == 1 && std::string(firstGuest.gamertag.data()) == "Second");
    Check("its second guest, on port 3", secondGuest.id == rig.second.userId && secondGuest.guestNumber == 2);
    Check("guests have neither voice nor purchases",
          !firstGuest.mayUseVoice && !firstGuest.mayPurchase && !secondGuest.mayUseVoice && !secondGuest.mayPurchase);
    Check("the user on port 2 has no guest", other.id == rig.first.userId && other.guestNumber == 0);
    Check("the presence service was told about the two users alone", rig.service.seen.size(), 2);
    live::UserState idle;
    CheckResult("a guest's state", live::SetUserState(0, idle), live::Result::GUEST_NOT_ALLOWED);
    CheckResult("its user's state", live::SetUserState(1, idle), live::Result::SUCCESS);
    rig.Run(Milliseconds(6000));
    Check("the user is published with its two guests",
          Contains(ListStates(rig.world.gateway, 0), FormatUserId(rig.second.userId) + " state=" + Hex(presence::MakeStateFlags(presence::STATE_ONLINE, 2))));
}

// --- Events, the log, the counters

// Events come oldest first, the newest thirty-two are kept, and the ones lost are counted.
void TestEvents()
{
    Rig rig;
    uint32_t dropped = live::GetDiagnostics().eventsDropped;
    live::Event event;
    Check("no event at first", !live::NextEvent(&event));
    int signedIn = 0;
    for (int round = 0; round < 20; round++) {
        if (rig.SignInFirst() == SignInState::SIGNED_IN)
            signedIn++;
        live::SignOut();
    }
    Check("twenty sign-ins and sign-outs", signedIn, 20);
    Check("forty events were made and eight lost", live::GetDiagnostics().eventsDropped - dropped, 8);
    std::string wanted;
    for (int round = 0; round < 16; round++)
        wanted += std::string(round == 0 ? "" : " ") + "0:success 1:success";
    Check("the thirty-two newest wait, oldest first", TakeEvents(), wanted);
    Check("and then none", !live::NextEvent(&event));

    static_cast<void>(rig.SignInFirst());
    Check("an event names its kind and result and nothing else",
          live::NextEvent(&event) && event.kind == EventKind::SIGNED_IN && event.result == live::Result::SUCCESS && event.port == 0 && event.lookup == 0 &&
              event.console == network::ANY_ADDRESS);
}

// The log: nothing by default, the sign-in's states at the first level, its steps and events at the second.
void TestLog()
{
    Rig rig;
    static_cast<void>(rig.SignInFirst());
    live::SignOut();
    Check("no line by default", logLines.size(), 0);

    live::SetLogLevel(live::LogLevel::STATES);
    static_cast<void>(rig.SignInFirst());
    live::SignOut();
    std::string states;
    for (const std::string &line : logLines)
        states += line + "\n";
    Check("the states of a sign-in", states,
          "live: signing in, result \"under way\"\nlive: signed in, result \"success\"\nlive: signed out, result \"success\"\n");

    logLines.clear();
    live::SetLogLevel(live::LogLevel::STEPS);
    rig.world.gateway.silent = true;
    static_cast<void>(rig.SignInFirst());
    bool allPrefixed = !logLines.empty();
    bool hasStep = false;
    bool hasEnd = false;
    bool hasEvent = false;
    for (const std::string &line : logLines) {
        allPrefixed = allPrefixed && line.starts_with("live: ") && line.find('\n') == std::string::npos;
        hasStep = hasStep || line.starts_with("live: step \"");
        hasEnd = hasEnd || (line.starts_with("live: the sign-in ended: ") && line.find("service code 0x80151001") != std::string::npos);
        hasEvent = hasEvent || line == "live: event \"sign-in ended\", result \"the service cannot be reached\"";
    }
    Check("every line starts with the area's name", allPrefixed);
    Check("the steps of a sign-in", hasStep);
    Check("the codes behind a failure", hasEnd);
    Check("the events", hasEvent);

    logLines.clear();
    live::SetLogLevel(live::LogLevel::NONE);
    rig.world.gateway.silent = false;
    static_cast<void>(rig.SignInFirst());
    Check("no line once the log is off", logLines.size(), 0);
}

// The sign-in's 90 seconds hold for the presence service's answer too.
void TestSignInLimit()
{
    Rig rig;
    // Each of the two names takes 40 seconds to look up; the presence service then never answers.
    rig.world.resolver.pendingCalls = 400;
    rig.server.silent = true;
    Milliseconds start = rig.world.now;
    live::SignInOptions options;
    options.players[0].user = rig.first.userId;
    CheckResult("a sign-in with slow name look-ups starts", rig.Start(options), live::Result::SUCCESS);
    rig.Run(Milliseconds(85000));
    CheckState("after 85 seconds it is under way", live::GetSignInState(), SignInState::SIGNING_IN);
    Check("and has reached the presence service", rig.server.segments.size() > 0);
    static_cast<void>(rig.Settle());
    Milliseconds taken = rig.world.now - start;
    Check("it ends for a service that cannot be reached", DescribeEnd(), WantedEnd(live::Result::SERVICE_UNREACHABLE));
    Check("at 90 seconds", taken >= Milliseconds(90000) && taken <= Milliseconds(90300));
}

// The network's thread is not held up by the sign-in's slow work. A second thread takes the lock as the network's
// thread does for its periodic call, every millisecond, while a sign-in runs on a hard disk whose every read and
// write takes 40 ms and whose tickets are not cached: the calls go on while the disk is busy, the thread never waits
// for the lock for as long as one disk operation, and the title's thread never holds it that long.
void TestSlowDisk()
{
    constexpr std::chrono::milliseconds DISK_DELAY{40};
    Rig rig;
    std::atomic<bool> isStopping{false};
    std::atomic<int> periodicCalls{0};
    std::atomic<int> callsWhileDiskBusy{0};
    std::atomic<int64_t> longestWaitMicroseconds{0};
    std::thread networkThread([&]() {
        while (!isStopping) {
            auto asked = std::chrono::steady_clock::now();
            {
                std::lock_guard lock(servicesMutex);
                auto waited = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - asked).count();
                if (waited > longestWaitMicroseconds)
                    longestWaitMicroseconds = waited;
                periodicCalls++;
                if (isDiskBusy)
                    callsWhileDiskBusy++;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    diskDelay = DISK_DELAY;
    diskOperationCount = 0;
    longestLockHold = std::chrono::microseconds{0};
    CheckState("a sign-in on a slow disk completes", rig.SignInFirst(), SignInState::SIGNED_IN);
    live::SignOut();
    int operations = diskOperationCount;
    std::chrono::microseconds longestHold = longestLockHold;
    diskDelay = std::chrono::milliseconds{0};
    isStopping = true;
    networkThread.join();
    // The stored accounts and the machine's account are read, the sign-in times, the combined ticket and the service
    // ticket are each read and written, and both ticket caches are looked into before that.
    Check("the sign-in read and wrote the disk at least ten times", operations >= 10);
    // With the lock held across the disk's work the calls would stop for each step's operations together, and none would
    // come while the disk is busy. How many come in an operation depends on the build machine's shortest sleep (a
    // millisecond on Linux, a timer tick of 15.6 ms on Windows), so the check asks for one in each.
    Check("the network thread's periodic call kept coming while the disk was busy: once in each disk operation at least",
          callsWhileDiskBusy >= operations);
    Check("it never waited for the lock for half a disk operation", longestWaitMicroseconds.load() < DISK_DELAY.count() * 500);
    Check("and the title's thread never held the lock that long", longestHold.count() < DISK_DELAY.count() * 500);
    std::printf("live_host: note: %d disk operations of %lld ms; the title's thread held the lock for %lld us at most, the network thread "
                "waited %lld us at most and made %d of its %d calls while the disk was busy\n",
                operations, static_cast<long long>(DISK_DELAY.count()), static_cast<long long>(longestHold.count()),
                static_cast<long long>(longestWaitMicroseconds.load()), callsWhileDiskBusy.load(), periodicCalls.load());
}

// A signed-in title's frames between two pulses make no heap allocation, and neither do the frames of a title that
// is signed out.
void TestSteadyUpdate()
{
    Rig rig;
    World &world = rig.world;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    // Until the gateway has confirmed the user's state, and then to just after a pulse.
    rig.Run(Milliseconds(6000));
    size_t seen = world.gateway.packets.size();
    while (world.gateway.packets.size() == seen)
        static_cast<void>(rig.Frame());
    rig.Run(Milliseconds(300));
    seen = world.gateway.packets.size();
    Check("the sign-in's one event", TakeEvents(), "0:success");
    size_t allocations = 0;
    SignInState state = SignInState::SIGNED_IN;
    live::Event event;
    int eventCount = 0;
    for (int frame = 0; frame < 40; frame++) {
        size_t before = allocationCount;
        state = live::Update();
        eventCount += live::NextEvent(&event) ? 1 : 0;
        static_cast<void>(live::GetUser(0));
        static_cast<void>(live::GetNATType());
        static_cast<void>(live::GetDiagnostics());
        allocations += allocationCount - before;
        world.Advance(FRAME);
    }
    world.RunService();
    Check("forty frames between two pulses", state == SignInState::SIGNED_IN && world.gateway.packets.size() == seen);
    Check("bring no event", eventCount, 0);
    Check("make no heap allocation", allocations, 0);

    live::SignOut();
    allocations = 0;
    for (int frame = 0; frame < 40; frame++) {
        size_t before = allocationCount;
        state = live::Update();
        allocations += allocationCount - before;
        world.Advance(FRAME);
    }
    Check("forty frames of a title that signed out make none", state == SignInState::SIGNED_OUT && allocations == 0);
    Check("the counter counts", allocationCount > 0);
}

// --- Sessions

constexpr uint32_t ATTRIBUTE_SKILL = live::MakeAttributeId(live::AttributeKind::INTEGER, 1);
constexpr uint32_t ATTRIBUTE_MAP = live::MakeAttributeId(live::AttributeKind::TEXT, 2);
constexpr uint32_t ATTRIBUTE_RULES = live::MakeAttributeId(live::AttributeKind::BLOB, 3);

// The ids the simulated matchmaking service gives its first sessions, and an id no service gave out.
constexpr live::SessionId FIRST_SESSION = {{0x8A, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x01}};
constexpr live::SessionId SECOND_SESSION = {{0x8A, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x02}};
constexpr live::SessionId UNKNOWN_SESSION = {{0x8A, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77}};
// A session the consoles of a test are in, with its key.
constexpr live::SessionId JOINED_SESSION = {{0x8A, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77}};
constexpr live::SessionKey JOINED_KEY = {{0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F}};

live::Attribute MakeInteger(uint32_t id, uint64_t value)
{
    live::Attribute attribute;
    attribute.id = id;
    attribute.kind = live::AttributeKind::INTEGER;
    attribute.integer = value;
    return attribute;
}

live::Attribute MakeText(uint32_t id, std::string_view text)
{
    live::Attribute attribute;
    attribute.id = id;
    attribute.kind = live::AttributeKind::TEXT;
    attribute.text = text;
    return attribute;
}

live::Attribute MakeBlob(uint32_t id, std::span<const std::byte> blob)
{
    live::Attribute attribute;
    attribute.id = id;
    attribute.kind = live::AttributeKind::BLOB;
    attribute.blob = blob;
    return attribute;
}

std::string FormatSecureAddress(network::Ipv4Address address)
{
    return std::to_string(address.octets[0]) + "." + std::to_string(address.octets[1]) + "." + std::to_string(address.octets[2]) + "." +
           std::to_string(address.octets[3]);
}

// The console's own address as hexadecimal digits.
std::string OwnAddressText()
{
    live::ConsoleAddress address = live::GetOwnConsoleAddress();
    return Dump(std::as_bytes(std::span(address.bytes)));
}

// Takes every waiting event; returns each as its kind, its result and the field its kind names:
// "2:success:session=8a01020304050601 5:success:console=0.0.1.2".
std::string TakeSessionEvents()
{
    std::string list;
    live::Event event;
    while (live::NextEvent(&event)) {
        if (!list.empty())
            list += " ";
        list += std::to_string(static_cast<int>(event.kind)) + ":" + live::DescribeResult(event.result);
        if (event.session != live::SessionId{})
            list += ":session=" + Dump(std::as_bytes(std::span(event.session.bytes)));
        if (event.console != network::ANY_ADDRESS)
            list += ":console=" + FormatSecureAddress(event.console);
        if (event.lookup != 0)
            list += ":lookup=" + std::to_string(event.lookup);
    }
    return list;
}

std::string SessionText(const live::SessionId &session)
{
    return Dump(std::as_bytes(std::span(session.bytes)));
}

// Runs frames until the title's create, update or delete has ended, 60 seconds at most; returns its result.
live::Result FinishSessionRequest(Rig *rig)
{
    for (int frame = 0; frame < 600 && live::GetSessionRequestResult() == live::Result::RUNNING; frame++)
        static_cast<void>(rig->Frame());
    return live::GetSessionRequestResult();
}

live::Result FinishSearch(Rig *rig)
{
    for (int frame = 0; frame < 600 && live::GetSearchRequestResult() == live::Result::RUNNING; frame++)
        static_cast<void>(rig->Frame());
    return live::GetSearchRequestResult();
}

// Creates a session with these slots and no attributes and runs frames until the service has answered.
live::Result CreateSession(Rig *rig, uint32_t publicOpen = 7)
{
    live::SessionOptions options;
    options.slots.publicOpen = publicOpen;
    options.slots.publicFilled = 1;
    live::Result started = live::StartCreateSession(options);
    return started == live::Result::SUCCESS ? FinishSessionRequest(rig) : started;
}

std::string DescribeSlots(const matchmaking::Slots &slots)
{
    return std::to_string(slots.publicOpen) + "/" + std::to_string(slots.publicFilled) + " public, " + std::to_string(slots.privateOpen) + "/" +
           std::to_string(slots.privateFilled) + " private";
}

// The attributes a message of the simulated service carried, each as its id and value.
std::string DescribeAttributes(const std::vector<simulated::StoredAttribute> &attributes)
{
    std::string list;
    for (const simulated::StoredAttribute &attribute : attributes) {
        list += Hex(attribute.id) + "=";
        if ((attribute.id & matchmaking::ATTRIBUTE_TYPE_MASK) == matchmaking::ATTRIBUTE_INTEGER)
            list += std::to_string(attribute.integer);
        else if ((attribute.id & matchmaking::ATTRIBUTE_TYPE_MASK) == matchmaking::ATTRIBUTE_STRING)
            list += Text(std::span(attribute.bytes).first(attribute.bytes.empty() ? 0 : attribute.bytes.size() - 1));
        else
            list += Dump(attribute.bytes);
        list += " ";
    }
    return list;
}

// Before the first sign-in every call of the sessions says so or gives nothing, and the pure functions give what the
// service's formats define.
void TestSessionCalls()
{
    live::SessionOptions options;
    std::array<std::byte, 512> reply;
    live::SearchOptions search;
    search.replyBuffer = reply;
    network::Ipv4Address address{};
    live::ConsoleAddress console{};
    live::SessionId session{};
    live::QualityTarget target{};
    uint32_t lookup = 77;
    const live::Result NOT_SIGNED_IN = live::Result::NOT_SIGNED_IN;
    Check("before the first sign-in the session requests say not signed in",
          live::StartCreateSession(options) == NOT_SIGNED_IN && live::StartUpdateSession(FIRST_SESSION, options) == NOT_SIGNED_IN &&
              live::StartDeleteSession(FIRST_SESSION) == NOT_SIGNED_IN && live::StartSearch(search) == NOT_SIGNED_IN &&
              live::StartFindSession(FIRST_SESSION, reply) == NOT_SIGNED_IN);
    Check("and so do the keys and the addresses",
          live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY) == NOT_SIGNED_IN && live::UnregisterSessionKey(JOINED_SESSION) == NOT_SIGNED_IN &&
              live::GetSecureAddress(console, JOINED_SESSION, &address) == NOT_SIGNED_IN &&
              live::GetConsoleAddress(address, &console, &session) == NOT_SIGNED_IN && live::ConnectToConsole(address) == NOT_SIGNED_IN &&
              live::ReleaseSecureAddress(address) == NOT_SIGNED_IN);
    Check("and the quality calls", live::StartListening(JOINED_SESSION, live::ListenOptions{}) == NOT_SIGNED_IN &&
                                       live::StartQualityLookup({&target, 1}, live::QualityOptions{}, &lookup) == NOT_SIGNED_IN && lookup == 0);
    live::StopListening(JOINED_SESSION);
    live::ReleaseQualityLookup(1);
    live::Session hosted{};
    live::SearchResult found{};
    live::Attribute attribute;
    live::QualityInfo info{};
    Check("nothing is hosted, found, connected or measured",
          !live::GetHostedSession(&hosted) && live::GetSearchResultCount() == 0 && !live::GetSearchResult(0, &found) &&
              !live::GetSearchResultAttribute(0, 0, &attribute) && live::GetConnectStatus(address) == live::ConnectStatus::LOST &&
              live::GetQualityPendingCount(1) == 0 && !live::GetQualityInfo(1, 0, &info));
    Check("the request results are success", live::GetSessionRequestResult() == live::Result::SUCCESS &&
                                                 live::GetSearchRequestResult() == live::Result::SUCCESS);
    Check("the console's own address is all zeros", live::GetOwnConsoleAddress() == live::ConsoleAddress{});

    Check("an attribute's id holds its kind and its number",
          Hex(ATTRIBUTE_SKILL) + " " + Hex(ATTRIBUTE_MAP) + " " + Hex(ATTRIBUTE_RULES) + " " + Hex(live::MakeAttributeId(live::AttributeKind::NONE, 0xFFFF)),
          "0x00000001 0x00100002 0x00200003 0x00F0FFFF");
    Check("the connect statuses", std::string(live::DescribeConnectStatus(live::ConnectStatus::IDLE)) + "/" +
                                      live::DescribeConnectStatus(live::ConnectStatus::PENDING) + "/" +
                                      live::DescribeConnectStatus(live::ConnectStatus::CONNECTED) + "/" +
                                      live::DescribeConnectStatus(live::ConnectStatus::LOST),
          "idle/connecting/connected/lost");
    const live::AttributeKind kinds[] = {live::AttributeKind::INTEGER, live::AttributeKind::TEXT, live::AttributeKind::BLOB};
    const matchmaking::ResultColumn columns[] = {{matchmaking::ATTRIBUTE_INTEGER, 0}, {matchmaking::ATTRIBUTE_STRING, 400}, {matchmaking::ATTRIBUTE_BLOB, 800}};
    Check("a reply's bytes for ten sessions with an integer, a text and a blob", live::GetSearchReplyBytes(10, kinds),
          matchmaking::GetSearchReplyBytes(10, columns));
    Check("which is more than ten times a text and a blob", live::GetSearchReplyBytes(10, kinds) > 10 * (800 + 800));
    Check("the least a reply buffer may be", live::GetSearchReplyBytes(1, {}), live::MIN_SEARCH_REPLY_BYTES);
    std::vector<std::string> names;
    bool distinct = true;
    for (int value = 0; value <= static_cast<int>(live::KeyExchangeOutcome::FAILED); value++) {
        std::string name = live::DescribeKeyExchangeOutcome(static_cast<live::KeyExchangeOutcome>(value));
        distinct = distinct && name != "unknown" && !Contains(names, name);
        names.push_back(name);
    }
    Check("every key-exchange outcome has a description of its own", distinct && names.size() == 17);
}

// A hosted session's life as a title sees it and as the service sees it: created with its slots and attributes,
// updated, deleted; one request at a time; what cannot be sent says why at once.
void TestHostedSession()
{
    Rig rig;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    Bytes rules = MakeRun(5, 0xA0);
    std::array<live::Attribute, 3> attributes = {MakeInteger(ATTRIBUTE_SKILL, 12), MakeText(ATTRIBUTE_MAP, "canyon"), MakeBlob(ATTRIBUTE_RULES, rules)};
    live::SessionOptions options;
    options.slots = {.publicOpen = 7, .publicFilled = 1, .privateOpen = 2, .privateFilled = 3};
    options.attributes = attributes;
    CheckResult("a session's creation starts", live::StartCreateSession(options), live::Result::SUCCESS);
    CheckResult("its result while it runs", live::GetSessionRequestResult(), live::Result::RUNNING);
    live::Session hosted{};
    Check("no session is hosted yet, and no event came", !live::GetHostedSession(&hosted) && TakeSessionEvents().empty());
    CheckResult("a second creation meanwhile", live::StartCreateSession(options), live::Result::BUSY);
    CheckResult("an update meanwhile", live::StartUpdateSession(FIRST_SESSION, options), live::Result::BUSY);
    CheckResult("a delete meanwhile", live::StartDeleteSession(FIRST_SESSION), live::Result::BUSY);
    CheckResult("the creation ends", FinishSessionRequest(&rig), live::Result::SUCCESS);
    Check("with one event that names the session", TakeSessionEvents(), "2:success:session=8a01020304050601");
    Check("the hosted session has the service's id", live::GetHostedSession(&hosted) && hosted.id == FIRST_SESSION);
    Check("and its key", rig.matches.sessions.size() == 1 && Dump(std::as_bytes(std::span(hosted.key.bytes))) == Dump(rig.matches.sessions[0].key));
    const simulated::SeenMatchMessage &created = rig.matches.seen.back();
    Check("the service was told the slots", DescribeSlots(created.slots), "7/1 public, 2/3 private");
    Check("the attributes with their ids", DescribeAttributes(created.attributes), "0x00000001=12 0x00100002=canyon 0x00200003=a0a1a2a3a4 ");
    Check("the title and the console's own address",
          created.titleId == TITLE_ID && Dump(created.consoleAddress) == OwnAddressText());
    Check("which has its public part", Dump(created.consoleAddress).substr(8, 12), "cb0071099cbb");

    // An update: the slots, and the attributes given.
    std::array<live::Attribute, 1> changed = {MakeText(ATTRIBUTE_MAP, "ridge")};
    options.slots = {.publicOpen = 5, .publicFilled = 3, .privateOpen = 2, .privateFilled = 3};
    options.attributes = changed;
    CheckResult("an update of a session the console does not host", live::StartUpdateSession(UNKNOWN_SESSION, options), live::Result::INVALID_ARGUMENT);
    CheckResult("leaves the last request's result", live::GetSessionRequestResult(), live::Result::SUCCESS);
    CheckResult("an update of the hosted session starts", live::StartUpdateSession(hosted.id, options), live::Result::SUCCESS);
    CheckResult("and ends", FinishSessionRequest(&rig), live::Result::SUCCESS);
    Check("with its event", TakeSessionEvents(), "2:success:session=8a01020304050601");
    const simulated::SeenMatchMessage &updated = rig.matches.seen.back();
    Check("the service was told the session, the new slots and the one attribute",
          Dump(updated.sessionId) + " " + DescribeSlots(updated.slots) + " " + DescribeAttributes(updated.attributes),
          "8a01020304050601 5/3 public, 2/3 private 0x00100002=ridge ");
    Check("and keeps the others", DescribeAttributes(rig.matches.sessions[0].attributes), "0x00000001=12 0x00100002=ridge 0x00200003=a0a1a2a3a4 ");

    // What cannot be sent.
    size_t seen = rig.matches.seen.size();
    std::array<live::Attribute, 1> wrong = {MakeInteger(ATTRIBUTE_MAP, 1)};
    options.attributes = wrong;
    CheckResult("an attribute whose kind is not its id's", live::StartCreateSession(options), live::Result::INVALID_ARGUMENT);
    wrong[0] = live::Attribute{};
    CheckResult("an attribute without a kind", live::StartCreateSession(options), live::Result::INVALID_ARGUMENT);
    std::string longText(live::MAX_ATTRIBUTE_TEXT_BYTES, 'x');
    wrong[0] = MakeText(ATTRIBUTE_MAP, longText);
    CheckResult("a text of 400 bytes, which its terminator makes 401", live::StartCreateSession(options), live::Result::TOO_LARGE);
    Bytes longBlob(live::MAX_ATTRIBUTE_BLOB_BYTES + 1);
    wrong[0] = MakeBlob(ATTRIBUTE_RULES, longBlob);
    CheckResult("a blob of 801 bytes", live::StartUpdateSession(hosted.id, options), live::Result::TOO_LARGE);
    std::vector<live::Attribute> many(live::MAX_ATTRIBUTES + 1, MakeInteger(ATTRIBUTE_SKILL, 1));
    options.attributes = many;
    CheckResult("65 attributes", live::StartCreateSession(options), live::Result::TOO_LARGE);
    Bytes fullBlob(live::MAX_ATTRIBUTE_BLOB_BYTES);
    std::vector<live::Attribute> heavy;
    for (uint16_t number = 0; number < 6; number++)
        heavy.push_back(MakeBlob(live::MakeAttributeId(live::AttributeKind::BLOB, number), fullBlob));
    options.attributes = heavy;
    CheckResult("attributes of more bytes than a message holds", live::StartCreateSession(options), live::Result::TOO_LARGE);
    std::string fullText(live::MAX_ATTRIBUTE_TEXT_BYTES - 1, 'y');
    std::array<live::Attribute, 2> full = {MakeText(ATTRIBUTE_MAP, fullText), MakeBlob(ATTRIBUTE_RULES, fullBlob)};
    options.attributes = full;
    rig.Run(Milliseconds(300));
    Check("none of them was sent, changed the last result or left an event",
          rig.matches.seen.size() == seen && live::GetSessionRequestResult() == live::Result::SUCCESS && TakeSessionEvents().empty());
    CheckResult("a text of 399 bytes and a blob of 800 are taken", live::StartUpdateSession(hosted.id, options), live::Result::SUCCESS);
    CheckResult("and reach the service", FinishSessionRequest(&rig), live::Result::SUCCESS);
    Check("whole", rig.matches.seen.back().attributes.size() == 2 && rig.matches.seen.back().attributes[0].bytes.size() == 400 &&
                       rig.matches.seen.back().attributes[1].bytes.size() == 800);
    static_cast<void>(TakeSessionEvents());

    // The delete.
    CheckResult("a delete of a session the console does not host", live::StartDeleteSession(UNKNOWN_SESSION), live::Result::INVALID_ARGUMENT);
    CheckResult("the delete of the hosted session starts", live::StartDeleteSession(hosted.id), live::Result::SUCCESS);
    Check("the console hosts it no longer", !live::GetHostedSession(&hosted));
    CheckResult("the delete ends", FinishSessionRequest(&rig), live::Result::SUCCESS);
    Check("with its event, and the service has no session", TakeSessionEvents() == "2:success:session=8a01020304050601" && rig.matches.sessions.empty());
    CheckResult("a second delete", live::StartDeleteSession(FIRST_SESSION), live::Result::INVALID_ARGUMENT);
    CheckResult("an update after the delete", live::StartUpdateSession(FIRST_SESSION, live::SessionOptions{}), live::Result::INVALID_ARGUMENT);
    Check("no call left the lock taken", lockDepth, 0);
}

// The console hosts the four sessions it created last; the newest is the one it names.
void TestHostedSessions()
{
    Rig rig;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    int created = 0;
    for (int number = 0; number < 5; number++)
        created += CreateSession(&rig) == live::Result::SUCCESS ? 1 : 0;
    Check("five sessions are created", created, 5);
    live::Session hosted{};
    Check("the newest is the hosted session", live::GetHostedSession(&hosted) && hosted.id.bytes[7] == 5);
    CheckResult("the first is no longer the console's to update", live::StartUpdateSession(FIRST_SESSION, live::SessionOptions{}),
                live::Result::INVALID_ARGUMENT);
    CheckResult("the second is", live::StartUpdateSession(SECOND_SESSION, live::SessionOptions{}), live::Result::SUCCESS);
    CheckResult("and its update ends", FinishSessionRequest(&rig), live::Result::SUCCESS);
    CheckResult("the newest is deleted", live::StartDeleteSession(hosted.id), live::Result::SUCCESS);
    CheckResult("and its delete ends", FinishSessionRequest(&rig), live::Result::SUCCESS);
    Check("the one before it is then the hosted session", live::GetHostedSession(&hosted) && hosted.id.bytes[7] == 4);
}

// A session request the service fails says why, in its result and its event.
void TestSessionFailures()
{
    {
        Rig rig;
        rig.matches.status = 500;
        rig.matches.extraHeaders = {"X-Err: 80155101"};
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        static_cast<void>(TakeEvents());
        CheckResult("a create the service refuses with a code of its own", CreateSession(&rig), live::Result::SERVICE_FAILED);
        Check("the code is kept", Hex(live::GetServiceCode()), "0x80155101");
        Check("the event says the same", TakeSessionEvents(), "2:the service failed");
        live::Session hosted{};
        Check("no session is hosted", !live::GetHostedSession(&hosted));
        CheckState("the sign-in stands", live::GetSignInState(), SignInState::SIGNED_IN);
    }
    {
        Rig rig;
        rig.matches.emptyHostReply = true;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        CheckResult("a create the service answers without a session", CreateSession(&rig), live::Result::FAILED);
    }
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        rig.server.refuseConnections = true;
        CheckResult("a service that takes no connection", CreateSession(&rig), live::Result::SERVICE_UNREACHABLE);
    }
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        rig.server.closeWithoutReply = true;
        CheckResult("a service that closes the connection without an answer", CreateSession(&rig), live::Result::SERVICE_UNREACHABLE);
    }
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        rig.Run(Milliseconds(1000));
        // The service takes the request and sends the start of a reply that never ends.
        rig.server.closeAfterReply = false;
        rig.server.answer = [](const simulated::SeenCall &) {
            return ToBytes("HTTP/1.1 200 OK\r\n");
        };
        Milliseconds start = rig.world.now;
        CheckResult("a service that never answers the request", CreateSession(&rig), live::Result::TIMED_OUT);
        Check("after 30 seconds", rig.world.now - start >= Milliseconds(30000) && rig.world.now - start < Milliseconds(31000));
    }
    {
        Rig rig;
        rig.matches.extraHeaders = {"X-Delay: 60000", "X-DelayFlags: 22"};
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        CheckResult("a create whose reply sets a delay", CreateSession(&rig), live::Result::SUCCESS);
        size_t seen = rig.matches.seen.size();
        CheckResult("a second create inside the delay", live::StartCreateSession(live::SessionOptions{}), live::Result::THROTTLED);
        rig.Run(Milliseconds(300));
        Check("is not sent", rig.matches.seen.size(), seen);
    }
    {
        Rig rig;
        rig.world.servers.serviceRules[logon::SERVICE_MATCHMAKING] = simulated::ServiceRule{.result = 0x80151101};
        CheckState("a user signs in without the matchmaking service", rig.SignInFirst(), SignInState::SIGNED_IN);
        CheckResult("a create", live::StartCreateSession(live::SessionOptions{}), live::Result::SERVICE_NOT_GRANTED);
        std::array<std::byte, 512> reply;
        live::SearchOptions search;
        search.replyBuffer = reply;
        CheckResult("a search", live::StartSearch(search), live::Result::SERVICE_NOT_GRANTED);
        Check("neither is under way", live::GetSessionRequestResult() != live::Result::RUNNING && live::GetSearchRequestResult() != live::Result::RUNNING);
    }
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        static_cast<void>(TakeEvents());
        rig.server.silent = true;
        std::array<std::byte, 512> reply;
        live::SearchOptions search;
        search.replyBuffer = reply;
        CheckResult("a create starts", live::StartCreateSession(live::SessionOptions{}), live::Result::SUCCESS);
        CheckResult("and a search", live::StartSearch(search), live::Result::SUCCESS);
        rig.Run(Milliseconds(500));
        live::SignOut();
        Check("a sign-out ends both, each with its event", TakeSessionEvents(), "1:success 2:not signed in 3:not signed in");
        Check("and their results say so", live::GetSessionRequestResult() == live::Result::NOT_SIGNED_IN &&
                                              live::GetSearchRequestResult() == live::Result::NOT_SIGNED_IN);
        CheckResult("a create after the sign-out", live::StartCreateSession(live::SessionOptions{}), live::Result::NOT_SIGNED_IN);
        rig.server.silent = false;
        CheckState("the user signs in again", rig.SignInFirst(), SignInState::SIGNED_IN);
        CheckResult("and a create runs", CreateSession(&rig), live::Result::SUCCESS);
    }
}

// A session of another console, as the simulated service holds it.
simulated::StoredSession MakeStoredSession(uint8_t number, const Bytes &hostAddress)
{
    simulated::StoredSession session;
    session.sessionId = {std::byte{0x8A}, std::byte{0x50}, std::byte{0x51}, std::byte{0x52}, std::byte{0x53}, std::byte{0x54}, std::byte{0x55},
                         static_cast<std::byte>(number)};
    session.key = MakeRun(16, static_cast<uint8_t>(0x10 * number));
    session.titleId = TITLE_ID;
    session.hostAddress = hostAddress;
    session.slots = {.publicOpen = 6, .privateOpen = 1, .publicFilled = 2, .privateFilled = 0};
    simulated::StoredAttribute skill;
    skill.id = ATTRIBUTE_SKILL;
    skill.integer = 40 + number;
    simulated::StoredAttribute map;
    map.id = ATTRIBUTE_MAP;
    // A text as its host sent it: with its terminating zero.
    map.bytes = ToBytes(std::string("map ") + std::to_string(number));
    map.bytes.push_back(std::byte{0});
    simulated::StoredAttribute rules;
    rules.id = ATTRIBUTE_RULES;
    rules.bytes = MakeRun(3, number);
    session.attributes = {skill, map, rules};
    return session;
}

// A search as a title sees it and as the service sees it: the query and its parameters, the sessions found with
// their attributes read in place, one session by its id, one search at a time beside a session request.
void TestSearch()
{
    Rig rig;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    Bytes hostAddress = MakeRun(36, 0x30);
    for (uint8_t number = 1; number <= 3; number++)
        rig.matches.sessions.push_back(MakeStoredSession(number, hostAddress));
    const live::AttributeKind kinds[] = {live::AttributeKind::INTEGER, live::AttributeKind::TEXT, live::AttributeKind::BLOB};
    Bytes reply(live::GetSearchReplyBytes(10, kinds));
    live::Attribute omitted;
    std::array<live::Attribute, 3> parameters = {MakeInteger(ATTRIBUTE_SKILL, 30), omitted, MakeText(0, "canyon")};
    live::SearchOptions search;
    search.query = 4;
    search.parameters = parameters;
    search.replyBuffer = reply;
    CheckResult("a search starts", live::StartSearch(search), live::Result::SUCCESS);
    Check("while it runs it has found nothing", live::GetSearchRequestResult() == live::Result::RUNNING && live::GetSearchResultCount() == 0);
    CheckResult("a second search meanwhile", live::StartSearch(search), live::Result::BUSY);
    CheckResult("a find meanwhile", live::StartFindSession(FIRST_SESSION, reply), live::Result::BUSY);
    CheckResult("a session's creation beside it starts", live::StartCreateSession(live::SessionOptions{}), live::Result::SUCCESS);
    CheckResult("the search ends", FinishSearch(&rig), live::Result::SUCCESS);
    CheckResult("and the creation", FinishSessionRequest(&rig), live::Result::SUCCESS);
    std::string events = TakeSessionEvents();
    Check("each with its event", events.find("3:success") != std::string::npos && events.find("2:success:session=") != std::string::npos);
    auto asked = std::find_if(rig.matches.seen.begin(), rig.matches.seen.end(), [](const simulated::SeenMatchMessage &message) {
        return message.path == matchmaking::SEARCH_PATH;
    });
    Check("the service was asked the query, with one user on the console", asked != rig.matches.seen.end() && asked->procedureIndex == 4 &&
                                                                               asked->userCount == 1 && asked->titleId == TITLE_ID);
    Check("its parameters carry their kinds alone, the one left out too", asked != rig.matches.seen.end() ? DescribeAttributes(asked->attributes) : "",
          "0x00000000=30 0x00F00000= 0x00100000=canyon ");

    Check("three sessions were found", live::GetSearchResultCount(), 3);
    live::SearchResult found{};
    Check("the second one", live::GetSearchResult(1, &found));
    Check("has its id, key and host", SessionText(found.session) + " " + Dump(std::as_bytes(std::span(found.key.bytes))) + " " +
                                          Dump(std::as_bytes(std::span(found.host.bytes))),
          "8a50515253545502 " + Dump(MakeRun(16, 0x20)) + " " + Dump(hostAddress));
    Check("its slots", found.slots.publicOpen == 6 && found.slots.publicFilled == 2 && found.slots.privateOpen == 1 && found.slots.privateFilled == 0);
    Check("and three attributes", found.attributeCount, 3);
    live::Attribute skill;
    live::Attribute map;
    live::Attribute rules;
    Check("which are read by their place", live::GetSearchResultAttribute(1, 0, &skill) && live::GetSearchResultAttribute(1, 1, &map) &&
                                               live::GetSearchResultAttribute(1, 2, &rules));
    Check("an integer", skill.kind == live::AttributeKind::INTEGER && skill.integer == 42 &&
                            skill.id == live::MakeAttributeId(live::AttributeKind::INTEGER, 0));
    Check("a text, inside the reply buffer", map.kind == live::AttributeKind::TEXT && map.text == "map 2" &&
                                                 map.text.data() >= reinterpret_cast<const char *>(reply.data()) &&
                                                 map.text.data() < reinterpret_cast<const char *>(reply.data() + reply.size()));
    Check("a blob, inside the reply buffer", rules.kind == live::AttributeKind::BLOB && Dump(rules.blob) == "020304" && rules.blob.data() >= reply.data() &&
                                                 rules.blob.data() < reply.data() + reply.size());
    Check("a place past the attributes, and one past the sessions", !live::GetSearchResultAttribute(1, 3, &skill) && !live::GetSearchResult(3, &found) &&
                                                                        !live::GetSearchResultAttribute(3, 0, &skill));

    // One session by its id.
    std::array<std::byte, live::MIN_SEARCH_REPLY_BYTES> small;
    live::SessionId wanted = {{0x8A, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x03}};
    CheckResult("a find by an id starts", live::StartFindSession(wanted, small), live::Result::SUCCESS);
    CheckResult("and ends", FinishSearch(&rig), live::Result::SUCCESS);
    Check("with the one session, without attributes", live::GetSearchResultCount() == 1 && live::GetSearchResult(0, &found) && found.session == wanted &&
                                                          found.attributeCount == 0);
    CheckResult("a find by an id no session has starts", live::StartFindSession(UNKNOWN_SESSION, small), live::Result::SUCCESS);
    CheckResult("and ends", FinishSearch(&rig), live::Result::SUCCESS);
    Check("with no session", live::GetSearchResultCount(), 0);
    static_cast<void>(TakeSessionEvents());

    // What cannot be asked, and what does not fit.
    search.maximumResults = 0;
    CheckResult("a search for no session", live::StartSearch(search), live::Result::INVALID_ARGUMENT);
    search.maximumResults = live::MAX_SEARCH_RESULTS + 1;
    CheckResult("a search for 51 sessions", live::StartSearch(search), live::Result::INVALID_ARGUMENT);
    search.maximumResults = 10;
    search.replyBuffer = std::span(reply).first(live::MIN_SEARCH_REPLY_BYTES - 1);
    CheckResult("a reply buffer under the least", live::StartSearch(search), live::Result::TOO_LARGE);
    CheckResult("the same for a find", live::StartFindSession(wanted, std::span(small).first(100)), live::Result::TOO_LARGE);
    Check("none of them left an event", TakeSessionEvents(), "");
    search.replyBuffer = small;
    CheckResult("a search with a buffer for less than the reply starts", live::StartSearch(search), live::Result::SUCCESS);
    CheckResult("and ends", FinishSearch(&rig), live::Result::SUCCESS);
    Check("with the sessions that fit", live::GetSearchResultCount() >= 1 && live::GetSearchResultCount() < 4);
    search.replyBuffer = reply;
    search.maximumResults = 2;
    CheckResult("a search that keeps two sessions starts", live::StartSearch(search), live::Result::SUCCESS);
    CheckResult("and ends", FinishSearch(&rig), live::Result::SUCCESS);
    Check("with two", live::GetSearchResultCount(), 2);

    // A search the service fails.
    rig.matches.status = 500;
    CheckResult("a search the service fails starts", live::StartSearch(search), live::Result::SUCCESS);
    CheckResult("and ends with the service's failure", FinishSearch(&rig), live::Result::SERVICE_FAILED);
    Check("its code is kept, and nothing is found", Hex(live::GetServiceCode()) == "0x8015511E" && live::GetSearchResultCount() == 0 &&
                                                        !live::GetSearchResult(0, &found));
}

// A console address that no console has: its Ethernet address and identification from a number.
live::ConsoleAddress MakeConsoleAddress(uint8_t number)
{
    live::ConsoleAddress address{};
    address.bytes = {10, 1, 2, number, 198, 51, 100, number, 0x0C, 0x02, 0x00, 0x50, 0xF2, 0x01, 0x02, number};
    for (size_t index = 16; index < address.bytes.size(); index++)
        address.bytes[index] = static_cast<uint8_t>(number + index);
    return address;
}

// The table of registered sessions and the secure addresses of their consoles, without a datagram.
void TestSessionKeys()
{
    Rig rig;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    CheckResult("a session's key is registered", live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY), live::Result::SUCCESS);
    CheckResult("the same session again", live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY), live::Result::ALREADY_REGISTERED);
    live::SessionId systemLink = JOINED_SESSION;
    systemLink.bytes[0] = 0x05;
    CheckResult("an id that is no online session's", live::RegisterSessionKey(systemLink, JOINED_KEY), live::Result::INVALID_ARGUMENT);

    network::Ipv4Address address{};
    live::ConsoleAddress console = MakeConsoleAddress(1);
    CheckResult("a secure address in a session that is not registered", live::GetSecureAddress(console, UNKNOWN_SESSION, &address),
                live::Result::NOT_REGISTERED);
    live::ConsoleAddress withoutPublicPart = console;
    std::fill_n(withoutPublicPart.bytes.begin() + 4, 4, uint8_t{0});
    CheckResult("of a console address without its public part", live::GetSecureAddress(withoutPublicPart, JOINED_SESSION, &address),
                live::Result::INVALID_ARGUMENT);
    CheckResult("of a console in the session", live::GetSecureAddress(console, JOINED_SESSION, &address), live::Result::SUCCESS);
    Check("it is 0.x.y.z", address.octets[0] == 0 && address != network::ANY_ADDRESS);
    Check("and idle", live::DescribeConnectStatus(live::GetConnectStatus(address)), "idle");
    network::Ipv4Address again{};
    CheckResult("the same console again", live::GetSecureAddress(console, JOINED_SESSION, &again), live::Result::SUCCESS);
    Check("has the same secure address", again == address);
    live::ConsoleAddress behind{};
    live::SessionId session{};
    CheckResult("the console behind the secure address", live::GetConsoleAddress(address, &behind, &session), live::Result::SUCCESS);
    Check("is the one it was made for, in its session", behind == console && session == JOINED_SESSION);
    CheckResult("the console behind an address that stands for none", live::GetConsoleAddress(network::Ipv4Address{{0, 9, 9, 9}}, &behind, &session),
                live::Result::INVALID_ARGUMENT);
    network::Ipv4Address own{};
    CheckResult("the console's own address", live::GetSecureAddress(live::GetOwnConsoleAddress(), JOINED_SESSION, &own), live::Result::SUCCESS);
    Check("is the loopback address", FormatSecureAddress(own), "127.0.0.1");
    CheckResult("a connection to an address that stands for nothing", live::ConnectToConsole(network::Ipv4Address{{0, 9, 9, 9}}),
                live::Result::INVALID_ARGUMENT);
    CheckResult("giving such an address back", live::ReleaseSecureAddress(network::Ipv4Address{{0, 9, 9, 9}}), live::Result::INVALID_ARGUMENT);
    CheckResult("giving the console's back", live::ReleaseSecureAddress(address), live::Result::SUCCESS);
    Check("leaves it standing for nothing", live::GetConnectStatus(address) == live::ConnectStatus::LOST &&
                                                live::GetConsoleAddress(address, &behind, &session) == live::Result::INVALID_ARGUMENT);

    int taken = 0;
    for (uint8_t number = 1; number <= live::MAX_CONSOLES; number++)
        taken += live::GetSecureAddress(MakeConsoleAddress(number), JOINED_SESSION, &address) == live::Result::SUCCESS ? 1 : 0;
    Check("thirty consoles get secure addresses", taken, 30);
    CheckResult("a thirty-first", live::GetSecureAddress(MakeConsoleAddress(31), JOINED_SESSION, &address), live::Result::TABLE_FULL);

    for (uint8_t number = 1; number < live::MAX_SESSION_KEYS; number++) {
        live::SessionId other = JOINED_SESSION;
        other.bytes[7] = number;
        CheckResult("another session is registered", live::RegisterSessionKey(other, JOINED_KEY), live::Result::SUCCESS);
    }
    CheckResult("a fifth session", live::RegisterSessionKey(UNKNOWN_SESSION, JOINED_KEY), live::Result::TABLE_FULL);
    CheckResult("a session is unregistered", live::UnregisterSessionKey(JOINED_SESSION), live::Result::SUCCESS);
    CheckResult("its consoles' addresses went with it", live::GetSecureAddress(MakeConsoleAddress(31), UNKNOWN_SESSION, &address),
                live::Result::NOT_REGISTERED);
    CheckResult("a session that is not registered", live::UnregisterSessionKey(JOINED_SESSION), live::Result::NOT_REGISTERED);
    CheckResult("its place is free again", live::RegisterSessionKey(UNKNOWN_SESSION, JOINED_KEY), live::Result::SUCCESS);
    rig.Run(Milliseconds(300));
    Check("none of this sent a datagram to another console or left an event", TakeSessionEvents(), "");

    // The keys stay through a sign-out and go with a shutdown.
    live::SignOut();
    CheckResult("after a sign-out the key is still registered", live::RegisterSessionKey(UNKNOWN_SESSION, JOINED_KEY), live::Result::ALREADY_REGISTERED);
    CheckResult("but no console can be connected to", live::ConnectToConsole(address), live::Result::NOT_SIGNED_IN);
    live::Shutdown();
    CheckResult("after a shutdown nothing is", live::RegisterSessionKey(UNKNOWN_SESSION, JOINED_KEY), live::Result::NOT_SIGNED_IN);
    Check("the sessions' place on the network stack was taken once and given back", stackStartCount == stackStopCount && rig.sockets == nullptr);
}

// The source and destination of an IP packet the network stack was handed, as "a.b.c.d>a.b.c.d".
std::string DescribePacketAddresses(const Bytes &packet)
{
    if (packet.size() < sessions::IP_HEADER_BYTES)
        return "short";
    auto format = [&packet](size_t offset) {
        std::string text;
        for (size_t index = 0; index < 4; index++)
            text += (index == 0 ? "" : ".") + std::to_string(std::to_integer<unsigned>(packet[offset + index]));
        return text;
    };
    return format(12) + ">" + format(16);
}

// A joining console: the key exchange a title starts with a host, the events for a console that connects and for one
// that is lost, the connections a title ends itself, and what the diagnostics say of the last key exchange.
void TestJoin()
{
    Rig rig;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    rig.AddOtherConsole(JOINED_SESSION, JOINED_KEY);
    simulated::SimulatedConsole &host = *rig.other;
    live::ConsoleAddress hostAddress = CopyAddress(host.address);
    CheckResult("the session's key is registered", live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY), live::Result::SUCCESS);
    network::Ipv4Address address{};
    CheckResult("the host gets a secure address", live::GetSecureAddress(hostAddress, JOINED_SESSION, &address), live::Result::SUCCESS);
    rig.Run(Milliseconds(300));
    Check("nothing was sent to it", host.initiatorMessages == 0 && live::GetConnectStatus(address) == live::ConnectStatus::IDLE);
    Check("no key exchange has arrived", live::GetDiagnostics().keyExchangesReceived == 0 &&
                                             live::GetDiagnostics().lastKeyExchange == live::KeyExchangeOutcome::NONE);
    CheckResult("the title connects to it", live::ConnectToConsole(address), live::Result::SUCCESS);
    Check("the exchange is under way", live::DescribeConnectStatus(live::GetConnectStatus(address)), "connecting");
    Check("without an event", TakeSessionEvents(), "");
    rig.Run(Milliseconds(400));
    Check("the host found the console's message valid", host.initiatorMessages == 1 && host.refusedMessages == 0);
    Check("the console is connected", live::DescribeConnectStatus(live::GetConnectStatus(address)), "connected");
    Check("and the title is told once", TakeSessionEvents(), "5:success:console=" + FormatSecureAddress(address));
    live::Diagnostics diagnostics = live::GetDiagnostics();
    Check("the diagnostics name the host's answer as accepted",
          diagnostics.keyExchangesReceived == 1 && diagnostics.keyExchangesDropped == 0 && diagnostics.lastKeyExchange == live::KeyExchangeOutcome::ACCEPTED);
    CheckResult("connecting again changes nothing", live::ConnectToConsole(address), live::Result::SUCCESS);

    // The host's packets reach the network stack as packets from its secure address.
    host.SendData(1000, 1000, ToBytes("welcome"));
    rig.Run(Milliseconds(200));
    Check("a datagram from the host is handed to the network stack", rig.stack.packets.size(), 1);
    Check("from the host's secure address to the interface's own", DescribePacketAddresses(rig.stack.packets.back()),
          FormatSecureAddress(address) + ">0.0.0.1");
    Check("with its data", Text(std::span(rig.stack.packets.back()).last(7)), "welcome");

    // The host says goodbye.
    host.SendDelete(gateway::DELETE_REASON_CLOSED);
    rig.Run(Milliseconds(200));
    Check("the host leaves: the title is told once", TakeSessionEvents(), "6:success:console=" + FormatSecureAddress(address));
    Check("its address is lost", live::DescribeConnectStatus(live::GetConnectStatus(address)), "lost");
    Check("and the network stack was told to reset its connections",
          rig.stack.resets.size() == 1 && Dump(rig.stack.resets[0]) == Dump(std::as_bytes(std::span(address.octets))));
    CheckResult("a connection to the lost address", live::ConnectToConsole(address), live::Result::INVALID_ARGUMENT);

    // Again, and the title ends it itself.
    network::Ipv4Address second{};
    CheckResult("the host gets a new secure address", live::GetSecureAddress(hostAddress, JOINED_SESSION, &second), live::Result::SUCCESS);
    Check("which is another one", second != address && live::GetConnectStatus(second) == live::ConnectStatus::IDLE);
    CheckResult("the title connects again", live::ConnectToConsole(second), live::Result::SUCCESS);
    rig.Run(Milliseconds(400));
    Check("and is told", TakeSessionEvents(), "5:success:console=" + FormatSecureAddress(second));
    size_t deletes = host.deleteReasons.size();
    CheckResult("the title gives the address back", live::ReleaseSecureAddress(second), live::Result::SUCCESS);
    rig.Run(Milliseconds(200));
    Check("the host is told", host.deleteReasons.size() == deletes + 1 && host.deleteReasons.back() == gateway::DELETE_REASON_UNREGISTERED);
    Check("and the title gets no event for what it did itself", TakeSessionEvents(), "");

    network::Ipv4Address third{};
    CheckResult("the host gets a third secure address", live::GetSecureAddress(hostAddress, JOINED_SESSION, &third), live::Result::SUCCESS);
    CheckResult("and is connected to", live::ConnectToConsole(third), live::Result::SUCCESS);
    rig.Run(Milliseconds(400));
    Check("the title is told", TakeSessionEvents(), "5:success:console=" + FormatSecureAddress(third));
    deletes = host.deleteReasons.size();
    CheckResult("the title unregisters the session's key", live::UnregisterSessionKey(JOINED_SESSION), live::Result::SUCCESS);
    rig.Run(Milliseconds(200));
    Check("the host is told, the address is lost, and no event comes",
          host.deleteReasons.size() == deletes + 1 && live::GetConnectStatus(third) == live::ConnectStatus::LOST && TakeSessionEvents().empty());

    // A host that does not answer.
    CheckResult("the key is registered again", live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY), live::Result::SUCCESS);
    host.silent = true;
    network::Ipv4Address fourth{};
    CheckResult("the host gets a fourth secure address", live::GetSecureAddress(hostAddress, JOINED_SESSION, &fourth), live::Result::SUCCESS);
    CheckResult("and is connected to", live::ConnectToConsole(fourth), live::Result::SUCCESS);
    Milliseconds start = rig.world.now;
    while (live::GetConnectStatus(fourth) == live::ConnectStatus::PENDING && rig.world.now - start < Milliseconds(20000))
        static_cast<void>(rig.Frame());
    Check("a host that never answers is lost after ten seconds", rig.world.now - start >= Milliseconds(9500) && rig.world.now - start <= Milliseconds(10500));
    Check("and the title is told", TakeSessionEvents(), "6:success:console=" + FormatSecureAddress(fourth));

    // A host whose keys differ.
    host.silent = false;
    host.corruptTag = true;
    network::Ipv4Address fifth{};
    CheckResult("the host gets a fifth secure address", live::GetSecureAddress(hostAddress, JOINED_SESSION, &fifth), live::Result::SUCCESS);
    CheckResult("and is connected to", live::ConnectToConsole(fifth), live::Result::SUCCESS);
    rig.Run(Milliseconds(500));
    diagnostics = live::GetDiagnostics();
    Check("an answer under other keys is dropped, and the diagnostics say why",
          live::GetConnectStatus(fifth) == live::ConnectStatus::PENDING && diagnostics.keyExchangesDropped >= 1 &&
              diagnostics.lastKeyExchange == live::KeyExchangeOutcome::WRONG_KEY);
    Check("which has a description", std::string(live::DescribeKeyExchangeOutcome(diagnostics.lastKeyExchange)), "the session's keys differ");
    Check("every datagram left with the lock held, and no call left it taken", unlockedSendCount == 0 && lockDepth == 0 && lockCount > 0);
}

// An IP packet with a datagram of dataBytes for a secure address, as the network stack hands one to Live's interface.
Bytes MakeStackDatagram(network::Ipv4Address to, size_t dataBytes)
{
    Bytes packet(sessions::IP_HEADER_BYTES + sessions::UDP_HEADER_BYTES + dataBytes, std::byte{0x55});
    std::fill_n(packet.begin(), sessions::IP_HEADER_BYTES + sessions::UDP_HEADER_BYTES, std::byte{0});
    packet[0] = std::byte{0x45};
    packet[2] = static_cast<std::byte>(packet.size() >> 8);
    packet[3] = static_cast<std::byte>(packet.size());
    packet[8] = std::byte{64};
    packet[9] = std::byte{17};
    std::copy(sessions::INTERFACE_ADDRESS.begin(), sessions::INTERFACE_ADDRESS.end(), packet.begin() + 12);
    std::memcpy(packet.data() + 16, to.octets.data(), to.octets.size());
    // Both ports 2000, and the datagram's length.
    size_t datagramBytes = sessions::UDP_HEADER_BYTES + dataBytes;
    packet[20] = packet[22] = std::byte{0x07};
    packet[21] = packet[23] = std::byte{0xD0};
    packet[24] = static_cast<std::byte>(datagramBytes >> 8);
    packet[25] = static_cast<std::byte>(datagramBytes);
    return packet;
}

// The limit the service sets on what the title sends to other consoles: the rate the title reads is the rate its
// packets are held to, and a datagram the limit drops is a send that succeeded.
void TestUpstreamLimit()
{
    Rig rig;
    // 3 840 bits a second, which a console raises to 4 000, with a burst of two seconds.
    rig.world.servers.bandwidth = 0x00000F02;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    uint32_t rate = live::GetConnectionInfo().upstreamLimitBitsPerSecond;
    Check("the limit a title reads", rate, 4000);
    rig.AddOtherConsole(JOINED_SESSION, JOINED_KEY);
    simulated::SimulatedConsole &host = *rig.other;
    network::Ipv4Address address{};
    CheckResult("the session's key is registered", live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY), live::Result::SUCCESS);
    CheckResult("the host gets a secure address", live::GetSecureAddress(CopyAddress(host.address), JOINED_SESSION, &address), live::Result::SUCCESS);
    CheckResult("the title connects to it", live::ConnectToConsole(address), live::Result::SUCCESS);
    rig.Run(Milliseconds(400));
    Check("the console is connected", live::DescribeConnectStatus(live::GetConnectStatus(address)), "connected");
    rig.Run(Milliseconds(3000));

    // A datagram of 172 bytes is 192 on the wire and 220 as an IP datagram. At 4 000 bits a second it costs 493 ms of
    // line time, so four fit the burst; at the 3 840 the service named it would cost 513 ms, and only three would.
    size_t received = host.received.size();
    size_t history = rig.world.network.history.size();
    int taken = 0;
    lockDepth++;
    for (int index = 0; index < 8; index++)
        taken += rig.sockets->SendPacket(MakeStackDatagram(address, 172)) == sessions::Result::SUCCESS ? 1 : 0;
    lockDepth--;
    Check("eight sends in a row all succeed", taken, 8);
    size_t wireBytes = rig.world.network.history.back().bytes.size();
    Check("each datagram is 192 bytes on the wire, 220 as an IP datagram", wireBytes == 192 && rig.world.network.history.size() - history == 4);
    rig.Run(Milliseconds(200));
    uint32_t cost = static_cast<uint32_t>(wireBytes + 28 + 26) * 8000 / rate + 1;
    Check("at the rate the title read each costs 493 ms of line time", cost, 493);
    Check("and as many reach the other console as that rate lets into the burst: four", host.received.size() - received, 2000 / cost);
    Check("the interface counts all eight as sent", rig.sockets->GetSentPacketCount() >= 8);

    live::SignOut();
    rig.Run(Milliseconds(300));
    Check("signed out, the limit reads as none", live::GetConnectionInfo().upstreamLimitBitsPerSecond, 0);
    rig.world.servers.bandwidth = 0x00000003;
    live::SignInOptions options;
    options.players[0].user = rig.second.userId;
    CheckResult("a sign-in with a word that names no rate", rig.Start(options), live::Result::SUCCESS);
    CheckState("completes", rig.Settle(), SignInState::SIGNED_IN);
    Check("and the title reads no limit", live::GetConnectionInfo().upstreamLimitBitsPerSecond, 0);
}

// A host: a joining console's key exchange is answered without a call of the title's, the title is told when the
// console is connected and when it is lost, and learns who is behind the secure address.
void TestHostJoined()
{
    Rig rig;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    CheckResult("the host registers its session's key", live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY), live::Result::SUCCESS);
    rig.AddOtherConsole(JOINED_SESSION, JOINED_KEY);
    simulated::SimulatedConsole &guest = *rig.other;
    live::ConsoleAddress ownAddress = live::GetOwnConsoleAddress();

    // A joining console that names another address as the host's than the one the host has.
    live::ConsoleAddress staleAddress = ownAddress;
    staleAddress.bytes[9] ^= 0x01;
    guest.StartExchange(std::as_bytes(std::span(staleAddress.bytes)), rig.GetPublicEndpoint());
    rig.Run(Milliseconds(300));
    live::Diagnostics diagnostics = live::GetDiagnostics();
    Check("a key exchange that names another address as the host's gets no answer", guest.responderMessages, 0);
    Check("and the diagnostics say why", diagnostics.keyExchangesReceived == 1 && diagnostics.keyExchangesDropped == 1 &&
                                             diagnostics.lastKeyExchange == live::KeyExchangeOutcome::OWN_ADDRESS_DIFFERS);

    guest.StartExchange(std::as_bytes(std::span(ownAddress.bytes)), rig.GetPublicEndpoint());
    rig.Run(Milliseconds(200));
    Check("one that names the host's address is answered", guest.responderMessages == 1 && guest.refusedMessages == 0);
    Check("the title is not told before the console's first packet", TakeSessionEvents(), "");
    // The joining console's first packet, a pulse when it has nothing to send, completes the exchange.
    rig.Run(Milliseconds(300));
    live::Event connected{};
    live::Event further{};
    Check("with the console's first packet the title is told of it, once",
          live::NextEvent(&connected) && connected.kind == EventKind::CONSOLE_CONNECTED && connected.console.octets[0] == 0 &&
              connected.console != network::ANY_ADDRESS && !live::NextEvent(&further));
    guest.SendData(1000, 1000, ToBytes("join"));
    rig.Run(Milliseconds(200));
    Check("its datagram reaches the network stack from that address",
          rig.stack.packets.size() == 1 && DescribePacketAddresses(rig.stack.packets[0]) == FormatSecureAddress(connected.console) + ">0.0.0.1");
    live::ConsoleAddress behind{};
    live::SessionId session{};
    CheckResult("the console behind the address", live::GetConsoleAddress(connected.console, &behind, &session), live::Result::SUCCESS);
    Check("is the joining console, in the session", behind == CopyAddress(guest.address) && session == JOINED_SESSION);
    Check("and it is connected", live::DescribeConnectStatus(live::GetConnectStatus(connected.console)), "connected");

    // The sign-in ends by itself: the consoles go with it, and the title is told of each.
    rig.world.gateway.SendDelete(gateway::DELETE_REASON_CLOSED);
    rig.Run(Milliseconds(300));
    Check("when the service drops the host, the sign-in's end and the console's loss are told",
          TakeSessionEvents(), "1:the connection was lost 6:success:console=" + FormatSecureAddress(connected.console));
    Check("the joining console was told that the host left", guest.deleteReasons.size(), 1);

    // The title signs out itself: the consoles are told, the title is not.
    CheckState("the user signs in again", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    ownAddress = live::GetOwnConsoleAddress();
    guest.StartExchange(std::as_bytes(std::span(ownAddress.bytes)), rig.GetPublicEndpoint());
    rig.Run(Milliseconds(300));
    guest.SendData(1000, 1000, ToBytes("again"));
    rig.Run(Milliseconds(200));
    Check("the console joins again", TakeSessionEvents().starts_with("5:success:console=0."));
    live::SignOut();
    rig.CarryDatagrams();
    Check("a sign-out tells the joining console at once", guest.deleteReasons.size(), 2);
    Check("and leaves the sign-out's event alone", TakeSessionEvents(), "1:success");
    Check("every datagram left with the lock held", unlockedSendCount, 0);
}

// Quality of service: the host's listener answers a searching console with the title's data, and a lookup measures
// hosts and says when it is done.
void TestQuality()
{
    Rig rig;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    rig.AddOtherConsole(JOINED_SESSION, JOINED_KEY);
    simulated::SimulatedConsole &other = *rig.other;
    live::ConsoleAddress ownAddress = live::GetOwnConsoleAddress();
    Bytes data = ToBytes("canyon 1/8");
    live::ListenOptions listen;
    listen.data = data;
    CheckResult("listening for a session that is not registered", live::StartListening(JOINED_SESSION, listen), live::Result::NOT_REGISTERED);
    CheckResult("the key is registered", live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY), live::Result::SUCCESS);
    Bytes tooMuch(live::MAX_QUALITY_DATA_BYTES + 1);
    listen.data = tooMuch;
    CheckResult("listening with 257 bytes of data", live::StartListening(JOINED_SESSION, listen), live::Result::INVALID_ARGUMENT);
    listen.data = data;
    CheckResult("the host listens", live::StartListening(JOINED_SESSION, listen), live::Result::SUCCESS);
    other.SendProbe(std::as_bytes(std::span(ownAddress.bytes)), rig.GetPublicEndpoint(), 0, true);
    rig.Run(Milliseconds(500));
    Check("a searching console's data request is answered with the title's data",
          other.qualityReplies.size() == 1 && other.qualityReplies[0].tagValid && Text(other.qualityReplies[0].data) == "canyon 1/8");
    listen.enabled = false;
    Bytes closed = ToBytes("full");
    listen.data = closed;
    CheckResult("a second call switches the listener off", live::StartListening(JOINED_SESSION, listen), live::Result::SUCCESS);
    other.SendProbe(std::as_bytes(std::span(ownAddress.bytes)), rig.GetPublicEndpoint(), 1, false);
    rig.Run(Milliseconds(500));
    Check("and a probe is answered with one reply that says so and has the new data",
          other.qualityReplies.size() == 2 && (other.qualityReplies[1].flags & sessions::REPLY_DISABLED) != 0 && Text(other.qualityReplies[1].data) == "full");
    live::StopListening(JOINED_SESSION);
    other.SendProbe(std::as_bytes(std::span(ownAddress.bytes)), rig.GetPublicEndpoint(), 2, false);
    rig.Run(Milliseconds(500));
    Check("after the listening stops nothing is answered", other.qualityReplies.size(), 2);
    live::StopListening(UNKNOWN_SESSION);

    // A lookup.
    other.qualityData = ToBytes("simulated host");
    live::QualityTarget target{CopyAddress(other.address), JOINED_SESSION, JOINED_KEY};
    std::array<live::QualityTarget, live::MAX_QUALITY_TARGETS + 1> targets;
    targets.fill(target);
    uint32_t lookup = 0;
    // The console's clock moves half a millisecond with each reading, so that a pair's two replies arrive apart.
    rig.world.environment.microsecondStep = 500;
    live::QualityOptions quality;
    quality.probes = 3;
    CheckResult("a lookup of no host", live::StartQualityLookup({}, quality, &lookup), live::Result::INVALID_ARGUMENT);
    CheckResult("of nine hosts", live::StartQualityLookup(targets, quality, &lookup), live::Result::TABLE_FULL);
    quality.probes = live::MAX_QUALITY_PROBES + 1;
    CheckResult("with 65 probes", live::StartQualityLookup({&target, 1}, quality, &lookup), live::Result::INVALID_ARGUMENT);
    quality.probes = 3;
    Check("none of them names a lookup", lookup, 0);
    CheckResult("a lookup of the other console starts", live::StartQualityLookup({&target, 1}, quality, &lookup), live::Result::SUCCESS);
    Check("it has a number that is not 0, and one host to do", lookup != 0 && live::GetQualityPendingCount(lookup) == 1);
    live::QualityInfo info{};
    Check("before the host is done with, nothing is measured and no data shown",
          live::GetQualityInfo(lookup, 0, &info) && !info.done && info.minimumRoundTripMilliseconds == 0xFFFF && info.data.empty());
    Check("a host past the targets", !live::GetQualityInfo(lookup, 1, &info));
    for (int frame = 0; frame < 150 && live::GetQualityPendingCount(lookup) != 0; frame++)
        static_cast<void>(rig.Frame());
    rig.Run(Milliseconds(300));
    Check("the lookup's end is told once, with its number", TakeSessionEvents(), "4:success:lookup=" + std::to_string(lookup));
    Check("the host is done with", live::GetQualityPendingCount(lookup) == 0 && live::GetQualityInfo(lookup, 0, &info) && info.done);
    Check("it answered three pairs of probes", info.contacted && !info.disabled && info.probesAnswered == 3 && info.probesSent >= 3);
    Check("with a round trip and both bandwidths", info.minimumRoundTripMilliseconds != 0xFFFF &&
                                                       info.minimumRoundTripMilliseconds <= info.medianRoundTripMilliseconds &&
                                                       info.upstreamBitsPerSecond > 0 && info.downstreamBitsPerSecond > 0);
    Check("and its data", Text(info.data), "simulated host");

    uint32_t second = 0;
    uint32_t third = 0;
    other.listenerDisabled = true;
    CheckResult("a second lookup starts beside the first", live::StartQualityLookup({&target, 1}, quality, &second), live::Result::SUCCESS);
    CheckResult("a third", live::StartQualityLookup({&target, 1}, quality, &third), live::Result::TABLE_FULL);
    Check("the second has another number", second != 0 && second != lookup && third == 0);
    rig.Run(Milliseconds(1000));
    Check("its end is told", TakeSessionEvents(), "4:success:lookup=" + std::to_string(second));
    Check("a host whose listener is off says so", live::GetQualityInfo(second, 0, &info) && info.done && info.contacted && info.disabled);
    live::ReleaseQualityLookup(lookup);
    Check("a released lookup is gone", !live::GetQualityInfo(lookup, 0, &info) && live::GetQualityPendingCount(lookup) == 0);
    other.silent = true;
    CheckResult("a lookup takes the released one's place", live::StartQualityLookup({&target, 1}, quality, &third), live::Result::SUCCESS);
    Check("under a new number", third != lookup && third != second);
    Milliseconds start = rig.world.now;
    while (live::GetQualityPendingCount(third) != 0 && rig.world.now - start < Milliseconds(30000))
        static_cast<void>(rig.Frame());
    Check("a host that never answers is done with after about ten seconds",
          rig.world.now - start >= Milliseconds(5000) && rig.world.now - start <= Milliseconds(12000));
    Check("as not contacted", live::GetQualityInfo(third, 0, &info) && info.done && !info.contacted && info.minimumRoundTripMilliseconds == 0xFFFF);
    rig.Run(Milliseconds(200));
    Check("and its end is told", TakeSessionEvents(), "4:success:lookup=" + std::to_string(third));
    Check("every datagram left with the lock held", unlockedSendCount, 0);
}

// The host address the simulated service holds for a session.
std::string StoredHostAddress(const Rig &rig, const live::SessionId &session)
{
    for (const simulated::StoredSession &stored : rig.matches.sessions) {
        if (Dump(stored.sessionId) == SessionText(session))
            return Dump(stored.hostAddress);
    }
    return "no such session";
}

// After a new sign-in the console has another address: Live advertises each session the console hosts again by
// itself and tells the title, or tells it that the session is lost.
void TestAdvertisedAgain()
{
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        CheckResult("a session is created", CreateSession(&rig), live::Result::SUCCESS);
        live::SessionOptions options;
        options.slots = {.publicOpen = 4, .publicFilled = 4, .privateOpen = 1, .privateFilled = 0};
        std::array<live::Attribute, 1> attributes = {MakeText(ATTRIBUTE_MAP, "canyon")};
        options.attributes = attributes;
        CheckResult("and updated", live::StartUpdateSession(FIRST_SESSION, options) == live::Result::SUCCESS ? FinishSessionRequest(&rig)
                                                                                                             : live::Result::FAILED,
                    live::Result::SUCCESS);
        std::string firstAddress = OwnAddressText();
        Check("the service holds the console's address as the host's", StoredHostAddress(rig, FIRST_SESSION), firstAddress);
        live::SignOut();
        static_cast<void>(TakeEvents());
        rig.Run(Milliseconds(500));
        size_t seen = rig.matches.seen.size();
        live::Session hosted{};
        Check("signed out, the console still hosts the session and nothing is sent for it", live::GetHostedSession(&hosted) && hosted.id == FIRST_SESSION &&
                                                                                                rig.matches.seen.size() == seen);

        // The next sign-in gives the console another public port, and so another address.
        rig.world.gateway.consolePublicPort = 40999;
        CheckState("the user signs in again", rig.SignInFirst(), SignInState::SIGNED_IN);
        std::string secondAddress = OwnAddressText();
        Check("the console has another address", secondAddress != firstAddress);
        CheckResult("while Live advertises the session, a request of the title's waits its turn", live::StartCreateSession(live::SessionOptions{}),
                    live::Result::BUSY);
        rig.Run(Milliseconds(1500));
        Check("the title is told that the session was advertised again", TakeSessionEvents(), "0:success 11:success:session=8a01020304050601");
        Check("the service holds the new address", StoredHostAddress(rig, FIRST_SESSION), secondAddress);
        const simulated::SeenMatchMessage &advertised = rig.matches.seen.back();
        Check("it got one update, with the slots of the title's last one and no attribute",
              rig.matches.seen.size() == seen + 1 && Dump(advertised.sessionId) == SessionText(FIRST_SESSION) &&
                  DescribeSlots(advertised.slots) == "4/4 public, 1/0 private" && advertised.attributes.empty());
        Check("and keeps the session's attributes", DescribeAttributes(rig.matches.sessions[0].attributes), "0x00100002=canyon ");
        CheckResult("the title's last request result is untouched", live::GetSessionRequestResult(), live::Result::SUCCESS);
        rig.Run(Milliseconds(2000));
        Check("the session is advertised once", rig.matches.seen.size() == seen + 1 && TakeSessionEvents().empty());
        CheckResult("the title's requests run again", CreateSession(&rig), live::Result::SUCCESS);
        static_cast<void>(TakeSessionEvents());

        // The service has dropped the first session meanwhile; the second stands.
        rig.world.gateway.SendDelete(gateway::DELETE_REASON_CLOSED);
        rig.Run(Milliseconds(300));
        Check("the service drops the console", TakeSessionEvents(), "1:the connection was lost");
        std::erase_if(rig.matches.sessions, [](const simulated::StoredSession &stored) {
            return Dump(stored.sessionId) == SessionText(FIRST_SESSION);
        });
        rig.world.gateway.consolePublicPort = 41000;
        CheckState("the user signs in a third time", rig.SignInFirst(), SignInState::SIGNED_IN);
        rig.Run(Milliseconds(3000));
        Check("the title is told of each hosted session, the oldest first: one lost, one advertised",
              TakeSessionEvents(), "0:success 12:the service failed:session=8a01020304050601 11:success:session=8a01020304050602");
        Check("the lost one's code is kept", Hex(live::GetServiceCode()), "0x80155100");
        Check("the console hosts the second alone", live::GetHostedSession(&hosted) && hosted.id == SECOND_SESSION &&
                                                        live::StartUpdateSession(FIRST_SESSION, live::SessionOptions{}) == live::Result::INVALID_ARGUMENT);
        Check("whose address the service holds", StoredHostAddress(rig, SECOND_SESSION), OwnAddressText());

        // A shutdown forgets the hosted sessions.
        live::SignOut();
        rig.world.gateway.consolePublicPort = 41001;
        CheckState("the user signs in a fourth time", rig.SignInFirst(), SignInState::SIGNED_IN);
        rig.Run(Milliseconds(1500));
        static_cast<void>(TakeSessionEvents());
        live::Shutdown();
        seen = rig.matches.seen.size();
        CheckState("after a shutdown the user signs in again", rig.SignInFirst(), SignInState::SIGNED_IN);
        rig.Run(Milliseconds(1500));
        Check("the console hosts nothing, and nothing is advertised",
              !live::GetHostedSession(&hosted) && rig.matches.seen.size() == seen && TakeSessionEvents() == "1:success 0:success");
    }
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        CheckResult("a session is created", CreateSession(&rig), live::Result::SUCCESS);
        live::SignOut();
        rig.world.servers.serviceRules[logon::SERVICE_MATCHMAKING] = simulated::ServiceRule{.result = 0x80151101};
        rig.world.tickets = ticket_cache::MemoryCacheStorage{};
        static_cast<void>(TakeEvents());
        CheckState("the user signs in again, without the matchmaking service", rig.SignInFirst(), SignInState::SIGNED_IN);
        rig.Run(Milliseconds(500));
        Check("the hosted session is lost, and the title is told why",
              TakeSessionEvents(), "0:success 12:the service is not available to this sign-in:session=8a01020304050601");
        live::Session hosted{};
        Check("the console hosts nothing", !live::GetHostedSession(&hosted));
    }
    {
        Rig rig;
        CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
        CheckResult("a session is created", CreateSession(&rig), live::Result::SUCCESS);
        live::SignOut();
        static_cast<void>(TakeEvents());
        rig.world.gateway.consolePublicPort = 40777;
        live::SignInOptions options;
        options.players[0].user = rig.first.userId;
        CheckResult("a sign-in starts", rig.Start(options), live::Result::SUCCESS);
        rig.server.silent = true;
        for (int frame = 0; frame < 100 && live::GetSignInState() == SignInState::SIGNING_IN; frame++)
            static_cast<void>(rig.Frame());
        rig.server.silent = false;
        live::SignOut();
        static_cast<void>(TakeEvents());
        CheckState("a sign-in that was cut short is followed by one that stands", rig.SignInFirst(), SignInState::SIGNED_IN);
        rig.Run(Milliseconds(1500));
        Check("which advertises the session", TakeSessionEvents(), "0:success 11:success:session=8a01020304050601");
    }
}

// A title that hosts a session, listens and is connected to another console: its steady frames make no heap
// allocation, and neither do the frames in which Live sends: a pulse to the gateway, a pulse to the other console,
// the answer to a quality probe.
void TestSteadySessions()
{
    Rig rig;
    World &world = rig.world;
    world.gateway.lossTimeoutSeconds = 600;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    CheckResult("a session is created", CreateSession(&rig), live::Result::SUCCESS);
    live::Session hosted{};
    Check("and hosted", live::GetHostedSession(&hosted));
    CheckResult("its key is registered", live::RegisterSessionKey(hosted.id, hosted.key), live::Result::SUCCESS);
    Bytes data = ToBytes("lobby");
    live::ListenOptions listen;
    listen.data = data;
    CheckResult("the host listens", live::StartListening(hosted.id, listen), live::Result::SUCCESS);
    rig.AddOtherConsole(hosted.id, hosted.key);
    simulated::SimulatedConsole &guest = *rig.other;
    live::ConsoleAddress ownAddress = live::GetOwnConsoleAddress();
    guest.StartExchange(std::as_bytes(std::span(ownAddress.bytes)), rig.GetPublicEndpoint());
    rig.Run(Milliseconds(6000));
    live::Event event{};
    network::Ipv4Address joined{};
    while (live::NextEvent(&event)) {
        if (event.kind == EventKind::CONSOLE_CONNECTED)
            joined = event.console;
    }
    Check("another console has joined", live::GetConnectStatus(joined) == live::ConnectStatus::CONNECTED);
    // To just after a pulse to the gateway.
    size_t seen = world.gateway.packets.size();
    while (world.gateway.packets.size() == seen)
        static_cast<void>(rig.Frame());
    rig.Run(Milliseconds(300));

    size_t allocations = 0;
    int eventCount = 0;
    live::QualityInfo info{};
    for (int frame = 0; frame < 30; frame++) {
        size_t before = allocationCount;
        static_cast<void>(live::Update());
        eventCount += live::NextEvent(&event) ? 1 : 0;
        static_cast<void>(live::GetConnectStatus(joined));
        static_cast<void>(live::GetHostedSession(&hosted));
        static_cast<void>(live::GetSessionRequestResult());
        static_cast<void>(live::GetSearchResultCount());
        static_cast<void>(live::GetQualityInfo(1, 0, &info));
        static_cast<void>(live::GetOwnConsoleAddress());
        static_cast<void>(live::GetDiagnostics());
        allocations += allocationCount - before;
        world.Advance(FRAME);
    }
    Check("thirty steady frames of a host with a joined console bring no event", eventCount, 0);
    Check("and make no heap allocation", allocations, 0);

    // Frames that send: the datagrams stay on the wire's own buffer, so that only Live's allocations count.
    rig.wire.holds = true;
    rig.wire.watched = guest.publicEndpoint;
    allocations = 0;
    guest.SendProbe(std::as_bytes(std::span(ownAddress.bytes)), rig.GetPublicEndpoint(), 0, true);
    rig.CarryDatagrams();
    for (int frame = 0; frame < 250; frame++) {
        size_t before = allocationCount;
        static_cast<void>(live::Update());
        allocations += allocationCount - before;
        world.Advance(FRAME);
    }
    Check("in 25 seconds Live sent pulses to the gateway", rig.wire.heldCount - rig.wire.heldForWatched >= 2);
    Check("and a quality reply and a pulse to the other console", rig.wire.heldForWatched >= 2);
    Check("the frames that sent them made no heap allocation", allocations, 0);
    CheckState("and the sign-in stands", live::GetSignInState(), SignInState::SIGNED_IN);
    rig.wire.holds = false;
}


// A console whose key exchange starts and fails between two steps of the title is lost like any other: the title is
// told once, though it never saw the exchange under way.
void TestLostBetweenSteps()
{
    Rig rig;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    CheckResult("a session's key is registered", live::RegisterSessionKey(JOINED_SESSION, JOINED_KEY), live::Result::SUCCESS);
    rig.AddOtherConsole(JOINED_SESSION, JOINED_KEY);
    rig.other->silent = true;
    network::Ipv4Address address{};
    CheckResult("a console that never answers gets a secure address", live::GetSecureAddress(CopyAddress(rig.other->address), JOINED_SESSION, &address),
                live::Result::SUCCESS);
    static_cast<void>(rig.Frame());
    Check("it is idle at the title's step", live::DescribeConnectStatus(live::GetConnectStatus(address)), "idle");
    CheckResult("the exchange with it starts", live::ConnectToConsole(address), live::Result::SUCCESS);
    // The exchange's ten seconds pass without a step of the title's: the associations are stepped as the network's
    // thread steps them on a console.
    for (int step = 0; step < 110; step++) {
        rig.world.Advance(FRAME);
        live::LockServices();
        live::GetSignIn()->peers.Update(rig.world.now);
        live::UnlockServices();
        rig.CarryDatagrams();
    }
    static_cast<void>(rig.Frame());
    Check("at the next step it is lost", live::DescribeConnectStatus(live::GetConnectStatus(address)), "lost");
    Check("and the title is told", TakeSessionEvents(), "6:success:console=" + FormatSecureAddress(address));
    rig.Run(Milliseconds(1000));
    Check("once", TakeSessionEvents(), "");
    // A console that was only given an address goes with the sign-in, which the title is told as well.
    network::Ipv4Address idle{};
    CheckResult("another console gets a secure address", live::GetSecureAddress(MakeConsoleAddress(2), JOINED_SESSION, &idle), live::Result::SUCCESS);
    static_cast<void>(rig.Frame());
    rig.world.gateway.SendDelete(gateway::DELETE_REASON_CLOSED);
    rig.Run(Milliseconds(300));
    Check("a console the title had an address for is lost with the sign-in, the one lost before is not told again", TakeSessionEvents(),
          "1:the connection was lost 6:success:console=" + FormatSecureAddress(idle));
}

// --- Friends

constexpr uint64_t ALPHA = 0x0009000000000101;
constexpr uint64_t BETA = 0x0009000000000102;
constexpr uint64_t GAMMA = 0x0009000000000103;
constexpr uint32_t OTHER_TITLE_ID = 0x4D530099;

template <typename Value>
void Append(Bytes *bytes, Value value)
{
    size_t offset = bytes->size();
    bytes->resize(offset + sizeof(Value));
    WriteLittleEndian<Value>(*bytes, offset, value);
}

void AppendBytes(Bytes *bytes, std::span<const std::byte> more)
{
    bytes->insert(bytes->end(), more.begin(), more.end());
}

// The data of a list change, a presence item, an invite and an invite's answer as a service queues them.
Bytes MakeChange(uint32_t version, uint64_t userId, uint16_t operation, std::string_view gamertag)
{
    Bytes data;
    Append<uint32_t>(&data, version);
    Append<uint64_t>(&data, userId);
    Append<uint16_t>(&data, operation);
    Append<uint32_t>(&data, 0);
    Append<uint16_t>(&data, static_cast<uint16_t>(gamertag.size()));
    AppendBytes(&data, ToBytes(gamertag));
    return data;
}

Bytes MakePresenceItem(uint64_t userId, uint32_t titleId, uint32_t flags, std::span<const uint8_t> session, std::string_view titleData)
{
    Bytes data;
    Append<uint64_t>(&data, userId);
    Append<uint32_t>(&data, titleId);
    Append<uint32_t>(&data, flags);
    AppendBytes(&data, std::as_bytes(session));
    Append<uint16_t>(&data, 0);
    Append<uint16_t>(&data, static_cast<uint16_t>(titleData.size()));
    AppendBytes(&data, ToBytes(titleData));
    return data;
}

Bytes MakeInviteItem(uint64_t userId, std::span<const uint8_t> session, uint32_t titleId, uint64_t time)
{
    Bytes data;
    Append<uint64_t>(&data, userId);
    AppendBytes(&data, std::as_bytes(session));
    Append<uint32_t>(&data, titleId);
    Append<uint64_t>(&data, time);
    return data;
}

Bytes MakeAnswerItem(uint64_t userId, uint16_t answer)
{
    Bytes data;
    Append<uint64_t>(&data, userId);
    data.resize(data.size() + 16);
    Append<uint16_t>(&data, answer);
    return data;
}

presence::Friend MakeServiceFriend(uint64_t userId, std::string_view gamertag, presence::FriendStatus status)
{
    presence::Friend entry;
    entry.userId = userId;
    entry.status = status;
    std::copy(gamertag.begin(), gamertag.end(), entry.gamertag.begin());
    return entry;
}

// The version of the notifications the simulated gateway and service name next: each must be higher than the last.
uint32_t notificationVersion = 1;

// Puts items in a queue of a user and has the gateway name the queue in its pulse replies; the dequeue's reply
// clears the queue's flag. inviteWaits sets the notification that an invitation waits, with a count one higher.
void QueueItems(Rig *rig, uint64_t userId, uint16_t queue, const std::vector<Bytes> &items, bool inviteWaits = false)
{
    std::vector<Bytes> &waiting = rig->service.queues[{userId, queue}];
    waiting.insert(waiting.end(), items.begin(), items.end());
    Bytes notifications;
    Append<uint64_t>(&notifications, userId);
    Append<uint32_t>(&notifications, 1 | notificationVersion << 8);
    Append<uint32_t>(&notifications, uint32_t{1} << queue);
    if (inviteWaits)
        Append<uint32_t>(&notifications, 2 << 2 | 0x80 | notificationVersion << 8);
    Append<uint32_t>(&notifications, 0);
    rig->world.gateway.pulseNotifications = notifications;
    Bytes cleared;
    Append<uint32_t>(&cleared, 1 | (notificationVersion + 1) << 8);
    Append<uint32_t>(&cleared, 0);
    rig->service.notificationWords[userId] = cleared;
    notificationVersion += 2;
}

// Takes every waiting event; returns kind, port and result of each: "7@0:success".
std::string TakePortEvents()
{
    std::string list;
    live::Event event;
    while (live::NextEvent(&event)) {
        if (!list.empty())
            list += " ";
        list += std::to_string(static_cast<int>(event.kind)) + "@" + std::to_string(event.port) + ":" + live::DescribeResult(event.result);
    }
    return list;
}

// Runs frames until the user's change has ended, 40 seconds at most; returns its result.
live::Result FinishChange(Rig *rig, int port)
{
    for (int frame = 0; frame < 400 && live::GetFriendsRequestResult(port) == live::Result::RUNNING; frame++)
        static_cast<void>(rig->Frame());
    return live::GetFriendsRequestResult(port);
}

// The friends of a port's user as text: "Alpha[online,joinable] Beta[request received] ".
std::string ListFriends(int port)
{
    std::array<live::Friend, live::MAX_FRIENDS> friends;
    size_t count = live::GetFriends(port, friends);
    std::string list;
    for (size_t index = 0; index < count; index++) {
        const live::Friend &entry = friends[index];
        std::string marks;
        const std::pair<bool, const char *> flags[] = {
            {entry.online, "online"},
            {entry.playing, "playing"},
            {entry.joinable, "joinable"},
            {entry.voice, "voice"},
            {entry.requestSent, "request sent"},
            {entry.requestReceived, "request received"},
            {entry.inviteSent, "invite sent"},
            {entry.inviteReceived, "invite received"},
            {entry.inviteAccepted, "invite accepted"},
            {entry.inviteRejected, "invite rejected"},
        };
        for (const auto &[set, name] : flags) {
            if (set)
                marks += std::string(marks.empty() ? "" : ",") + name;
        }
        list += std::string(entry.gamertag.data()) + "[" + marks + "] ";
    }
    return list;
}

// The messages the presence service got since a mark, each as its type in hexadecimal.
std::string ListMessageTypes(const Rig &rig, size_t from)
{
    std::string list;
    for (size_t index = from; index < rig.service.messages.size(); index++) {
        char text[16];
        std::snprintf(text, sizeof(text), "%X ", static_cast<unsigned>(rig.service.messages[index].header.type));
        list += text;
    }
    return list;
}

// A rig whose first user has a friend and a request received at the service, and one muted user.
void GiveFriends(Rig *rig)
{
    simulated::ServiceUser &user = rig->service.users[rig->first.userId];
    user.friendsVersion = 5;
    user.friends = {MakeServiceFriend(ALPHA, "Alpha", presence::FriendStatus::FRIEND),
                    MakeServiceFriend(BETA, "Beta", presence::FriendStatus::REQUEST_RECEIVED)};
    user.muteVersion = 2;
    user.mutedUsers = {0x0009000000000201};
}

// The calls of the friends header and what each answers without a sign-in, for a port without a user and for a guest.
void TestFriendCalls()
{
    Rig rig;
    GiveFriends(&rig);
    std::array<live::Friend, 4> friends;
    std::array<live::UserId, 4> muted;
    std::array<live::UserId, 1> invited = {ALPHA};
    CheckResult("watching before any sign-in", live::WatchFriends(0), live::Result::NOT_SIGNED_IN);
    Check("no friends and no muted users before any sign-in", live::GetFriends(0, friends) == 0 && live::GetMutedUsers(0, muted) == 0);
    Check("every change before any sign-in is refused",
          live::RequestFriend(0, GAMMA) == live::Result::NOT_SIGNED_IN &&
              live::AnswerFriendRequest(0, BETA, live::RequestAnswer::ACCEPT) == live::Result::NOT_SIGNED_IN &&
              live::RemoveFriend(0, ALPHA) == live::Result::NOT_SIGNED_IN && live::InviteFriends(0, JOINED_SESSION, invited) == live::Result::NOT_SIGNED_IN &&
              live::RevokeInvites(0, JOINED_SESSION, {}) == live::Result::NOT_SIGNED_IN &&
              live::AnswerInvite(0, ALPHA, live::InviteAnswer::ACCEPT) == live::Result::NOT_SIGNED_IN &&
              live::MuteUser(0, GAMMA) == live::Result::NOT_SIGNED_IN && live::UnmuteUser(0, GAMMA) == live::Result::NOT_SIGNED_IN);
    Check("no notification and no result of a change", live::GetNotifications(0) == 0 && live::GetFriendsRequestResult(0) == live::Result::SUCCESS);
    live::StopWatchingFriends(0);
    live::AcknowledgeNewInvite(0);

    live::SignInOptions options;
    options.players[0].user = rig.first.userId;
    options.players[2].guestOfPort = 0;
    CheckResult("a user and its guest sign in", rig.Start(options), live::Result::SUCCESS);
    CheckResult("watching while the sign-in is under way", live::WatchFriends(0), live::Result::NOT_SIGNED_IN);
    CheckState("they are signed in", rig.Settle(), SignInState::SIGNED_IN);
    CheckResult("watching on a port without a user", live::WatchFriends(1), live::Result::NOT_SIGNED_IN);
    CheckResult("watching for a guest", live::WatchFriends(2), live::Result::GUEST_NOT_ALLOWED);
    CheckResult("watching on a port that does not exist", live::WatchFriends(4), live::Result::INVALID_ARGUMENT);
    CheckResult("and on a negative one", live::WatchFriends(-1), live::Result::INVALID_ARGUMENT);
    CheckResult("a guest's request", live::RequestFriend(2, GAMMA), live::Result::GUEST_NOT_ALLOWED);
    Check("a guest has no friends, muted users or notifications",
          live::GetFriends(2, friends) == 0 && live::GetMutedUsers(2, muted) == 0 && live::GetNotifications(2) == 0);
    CheckResult("the result of a change on a port that does not exist", live::GetFriendsRequestResult(7), live::Result::INVALID_ARGUMENT);
    Check("the list without watching is the one the sign-in found, with nobody's state", ListFriends(0), "Beta[request received] Alpha[] ");
    Check("room for one friend gives the first", live::GetFriends(0, std::span(friends).first(1)) == 1 && friends[0].id == BETA);
    Check("the muted users", live::GetMutedUsers(0, muted) == 1 && muted[0] == 0x0009000000000201);
    Check("a request that waits in the list is a notification", live::GetNotifications(0), live::NOTIFICATION_FRIEND_REQUEST);
}

// A watched list follows the service's queues: each item reaches the list, the title is told, and a friend reads as
// the service describes it.
void TestFriendsList()
{
    Rig rig;
    GiveFriends(&rig);
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    static_cast<void>(TakeEvents());
    // Without watching, the queues stay as they are.
    QueueItems(&rig, rig.first.userId, 1, {MakeChange(6, GAMMA, 3, "Gamma")});
    rig.Run(Milliseconds(6000));
    Check("a list that is not watched fetches nothing", ListFriends(0) == "Beta[request received] Alpha[] " && rig.service.messages.empty());
    Check("opening the list is told once", TakePortEvents(), "");
    static_cast<void>(rig.Frame());
    Check("as a change of the list", TakePortEvents(), "7@0:success");

    CheckResult("the list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    CheckResult("watching it twice changes nothing", live::WatchFriends(0), live::Result::SUCCESS);
    rig.Run(Milliseconds(6000));
    Check("the waiting change reaches the list", ListFriends(0), "Beta[request received] Alpha[] Gamma[] ");
    Check("and the title is told", TakePortEvents(), "7@0:success");
    Check("the queue was fetched with one dequeue", ListMessageTypes(rig, 0), "8 ");

    std::array<uint8_t, 8> friendSession = {0x81, 2, 3, 4, 5, 6, 7, 8};
    uint32_t state = presence::STATE_ONLINE | presence::STATE_PLAYING | presence::STATE_JOINABLE | presence::STATE_VOICE;
    QueueItems(&rig, rig.first.userId, 2, {MakePresenceItem(ALPHA, TITLE_ID, state, friendSession, "level 3")});
    rig.Run(Milliseconds(6000));
    Check("a friend's state reaches the list, and the friend sorts first among the friends", ListFriends(0),
          "Beta[request received] Alpha[online,playing,joinable,voice] Gamma[] ");
    std::array<live::Friend, live::MAX_FRIENDS> friends;
    size_t count = live::GetFriends(0, friends);
    const live::Friend &alpha = friends[1];
    Check("with the friend's id, title, session and title data",
          count == 3 && alpha.id == ALPHA && alpha.titleId == TITLE_ID && alpha.session.bytes == friendSession && alpha.stateDataBytes == 7 &&
              std::memcmp(alpha.stateData.data(), "level 3", 7) == 0 && alpha.inviteTime == 0);
    Check("the title is told of the change", TakePortEvents(), "7@0:success");
    QueueItems(&rig, rig.first.userId, 2, {MakePresenceItem(ALPHA, 0, 0, std::array<uint8_t, 8>{}, "")});
    rig.Run(Milliseconds(6000));
    Check("a friend who went offline has no state", ListFriends(0), "Beta[request received] Alpha[] Gamma[] ");
    static_cast<void>(TakePortEvents());

    live::StopWatchingFriends(0);
    size_t messages = rig.service.messages.size();
    QueueItems(&rig, rig.first.userId, 1, {MakeChange(7, GAMMA, 4, "Gamma")});
    rig.Run(Milliseconds(6000));
    Check("a list whose watching stopped fetches nothing more", rig.service.messages.size() == messages && TakePortEvents().empty());
    CheckResult("watched again", live::WatchFriends(0), live::Result::SUCCESS);
    rig.Run(Milliseconds(6000));
    Check("it takes what waited", ListFriends(0), "Beta[request received] Alpha[] ");
}

// A user's own changes: each is a message to the presence service whose end the title is told, one at a time, with
// the local checks' answers at once.
void TestFriendChanges()
{
    Rig rig;
    GiveFriends(&rig);
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    CheckResult("the list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    static_cast<void>(rig.Frame());
    static_cast<void>(TakeEvents());

    CheckResult("a request to a user starts", live::RequestFriend(0, GAMMA), live::Result::SUCCESS);
    CheckResult("and is under way", live::GetFriendsRequestResult(0), live::Result::RUNNING);
    CheckResult("a second change meanwhile", live::MuteUser(0, GAMMA), live::Result::BUSY);
    CheckResult("the service takes it", FinishChange(&rig, 0), live::Result::SUCCESS);
    Check("the title is told of its end", TakePortEvents(), "9@0:success");
    Check("the service got the request, with the user it names",
          rig.service.messages.back().header.type == 0x3EC && ReadLittleEndian<uint64_t>(rig.service.messages.back().whole, 0x28) == GAMMA);
    CheckResult("a request to oneself", live::RequestFriend(0, rig.first.userId), live::Result::INVALID_ARGUMENT);
    CheckResult("a request to a friend", live::RequestFriend(0, ALPHA), live::Result::ALREADY_IN_LIST);
    CheckResult("an answer for a user who is not in the list", live::AnswerFriendRequest(0, GAMMA, live::RequestAnswer::ACCEPT), live::Result::NOT_IN_LIST);
    Check("a call that is refused leaves no event and no change under way",
          TakePortEvents().empty() && live::GetFriendsRequestResult(0) == live::Result::SUCCESS);
    // The service's verdict on the request comes through the queue.
    live::SetLogLevel(live::LogLevel::STATES);
    logLines.clear();
    QueueItems(&rig, rig.first.userId, 1, {MakeChange(6, GAMMA, 1, "Gamma")});
    rig.Run(Milliseconds(6000));
    Check("the request shows in the list once the service confirms it", ListFriends(0), "Beta[request received] Gamma[request sent] Alpha[] ");
    Check("the list change has a line at the STATES level, with the user's id cut to four digits", std::ranges::any_of(logLines, [](const std::string &line) {
        return line.starts_with("live: friends list change: queue 1, operation 1, code 0x00000000, user ...") &&
               line.ends_with("state 0x00000000 to 0x40000000, this sign-in's own request");
    }));
    logLines.clear();
    CheckResult("an answer to a request this user sent is refused", live::AnswerFriendRequest(0, GAMMA, live::RequestAnswer::DECLINE),
                live::Result::INVALID_ARGUMENT);
    Check("and the refusal has a line with its code", std::ranges::any_of(logLines, [](const std::string &line) {
        return line.find("a friends change was refused at its start: \"invalid argument\", code 0x80152004") != std::string::npos;
    }));
    live::SetLogLevel(live::LogLevel::NONE);
    static_cast<void>(TakePortEvents());
    CheckResult("an answer to a request this user sent", live::AnswerFriendRequest(0, GAMMA, live::RequestAnswer::ACCEPT), live::Result::INVALID_ARGUMENT);

    CheckResult("the received request is accepted", live::AnswerFriendRequest(0, BETA, live::RequestAnswer::ACCEPT), live::Result::SUCCESS);
    Check("the service takes the acceptance", FinishChange(&rig, 0) == live::Result::SUCCESS && rig.service.messages.back().header.type == 0x3EE);
    Check("the user is a friend once the service has taken the accept", ListFriends(0), "Gamma[request sent] Alpha[] Beta[] ");
    QueueItems(&rig, rig.first.userId, 1, {MakeChange(7, BETA, 3, "Beta")});
    rig.Run(Milliseconds(6000));
    Check("and the list change that follows says the same", ListFriends(0), "Gamma[request sent] Alpha[] Beta[] ");
    static_cast<void>(TakePortEvents());

    CheckResult("the request this user sent is taken back", live::RemoveFriend(0, GAMMA), live::Result::SUCCESS);
    Check("the entry leaves the list at once", ListFriends(0), "Alpha[] Beta[] ");
    Check("the service takes the removal", FinishChange(&rig, 0) == live::Result::SUCCESS && rig.service.messages.back().header.type == 0x3ED);
    Check("the title is told of the list's change and of the change's end", TakePortEvents(), "7@0:success 9@0:success");

    // A request from another user, declined for good.
    QueueItems(&rig, rig.first.userId, 0, {MakeChange(9, GAMMA, 2, "Gamma")});
    rig.Run(Milliseconds(6000));
    Check("a request arrives", ListFriends(0), "Gamma[request received] Alpha[] Beta[] ");
    Check("and is a notification", live::GetNotifications(0), live::NOTIFICATION_FRIEND_REQUEST);
    CheckResult("it is declined for good", live::AnswerFriendRequest(0, GAMMA, live::RequestAnswer::BLOCK), live::Result::SUCCESS);
    Check("the service takes the decline with its block word",
          FinishChange(&rig, 0) == live::Result::SUCCESS && rig.service.messages.back().header.type == 0x3EF &&
              ReadLittleEndian<uint32_t>(rig.service.messages.back().whole, 0x30) == 1);
    Check("the entry is gone and the notification with it", ListFriends(0) == "Alpha[] Beta[] " && live::GetNotifications(0) == 0);
    QueueItems(&rig, rig.first.userId, 0, {MakeChange(10, GAMMA, 2, "Gamma")});
    rig.Run(Milliseconds(6000));
    CheckResult("a plain decline", live::AnswerFriendRequest(0, GAMMA, live::RequestAnswer::DECLINE), live::Result::SUCCESS);
    Check("has no block word", FinishChange(&rig, 0) == live::Result::SUCCESS && ReadLittleEndian<uint32_t>(rig.service.messages.back().whole, 0x30) == 0);
    static_cast<void>(TakePortEvents());

    // What the service refuses, and a change the sign-in's end cuts short.
    rig.service.changeHeaders = {"X-Err: 80152003"};
    CheckResult("a change the service refuses starts", live::RequestFriend(0, GAMMA), live::Result::SUCCESS);
    CheckResult("and ends with the service's failure", FinishChange(&rig, 0), live::Result::SERVICE_FAILED);
    Check("whose code the title can read, with the event", live::GetServiceCode() == 0x80152003 && TakePortEvents() == "9@0:the service failed");
    rig.service.changeHeaders.clear();
    rig.server.silent = true;
    CheckResult("a change the service never answers starts", live::RequestFriend(0, GAMMA), live::Result::SUCCESS);
    live::SignOut();
    Check("the sign-out ends it", live::GetFriendsRequestResult(0) == live::Result::NOT_SIGNED_IN &&
                                      TakePortEvents() == "1@0:success 9@0:not signed in");
    rig.server.silent = false;
}

// A request by gamertag: the checks at once, and the service's verdict through the watched list.
void TestGamertagRequest()
{
    Rig rig;
    GiveFriends(&rig);
    CheckResult("a request by gamertag before any sign-in", live::RequestFriendByGamertag(0, "Gamma"), live::Result::NOT_SIGNED_IN);
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    CheckResult("with a list that is not watched", live::RequestFriendByGamertag(0, "Gamma"), live::Result::FAILED);
    CheckResult("the list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    static_cast<void>(rig.Frame());
    static_cast<void>(TakeEvents());
    CheckResult("an empty name", live::RequestFriendByGamertag(0, ""), live::Result::INVALID_ARGUMENT);
    CheckResult("a name of sixteen characters", live::RequestFriendByGamertag(0, "Sixteen Letters!"), live::Result::INVALID_ARGUMENT);
    CheckResult("the user's own gamertag", live::RequestFriendByGamertag(0, "player ONE"), live::Result::INVALID_ARGUMENT);
    CheckResult("a friend's gamertag", live::RequestFriendByGamertag(0, "ALPHA"), live::Result::ALREADY_IN_LIST);
    CheckResult("the gamertag of a user whose request waits", live::RequestFriendByGamertag(0, "beta"), live::Result::ALREADY_IN_LIST);
    CheckResult("a port without a user", live::RequestFriendByGamertag(2, "Gamma"), live::Result::NOT_SIGNED_IN);
    Check("none of them sent a message or left an event", rig.service.messages.empty() && TakePortEvents().empty());

    CheckResult("a request by gamertag starts", live::RequestFriendByGamertag(0, "Gamma"), live::Result::SUCCESS);
    rig.Run(Milliseconds(2000));
    const Bytes &named = rig.service.messages.back().whole;
    Check("the service got the message with the gamertag",
          rig.service.messages.back().header.type == 0x416 && Text(std::span(named).subspan(0x36, 6)) == std::string("Gamma\0", 6));
    CheckResult("the service's reply does not end it", live::GetGamertagRequestResult(0), live::Result::RUNNING);
    CheckResult("a second request by gamertag meanwhile", live::RequestFriendByGamertag(0, "Delta"), live::Result::BUSY);
    // The user's other changes go on beside it.
    CheckResult("a mute beside it starts", live::MuteUser(0, GAMMA), live::Result::SUCCESS);
    CheckResult("and is taken by the service", FinishChange(&rig, 0), live::Result::SUCCESS);
    Check("its end is told, and the request by gamertag still runs",
          TakePortEvents() == "9@0:success 7@0:success" && live::GetGamertagRequestResult(0) == live::Result::RUNNING);
    QueueItems(&rig, rig.first.userId, 1, {MakeChange(6, GAMMA, 1, "Gamma")});
    rig.Run(Milliseconds(6000));
    CheckResult("the request showing in the list ends it", live::GetGamertagRequestResult(0), live::Result::SUCCESS);
    Check("the title is told of the request's end and of the list's change", TakePortEvents(), "13@0:success 7@0:success");
    CheckResult("the result of the user's other changes is its own", live::GetFriendsRequestResult(0), live::Result::SUCCESS);
    Check("the user is in the list, asked", ListFriends(0), "Beta[request received] Gamma[request sent] Alpha[] ");
    QueueItems(&rig, rig.first.userId, 1, {MakeChange(6, GAMMA, 1, "Gamma")});
    rig.Run(Milliseconds(6000));
    Check("the same item handed out again leaves no event and no new result",
          TakePortEvents().empty() && live::GetGamertagRequestResult(0) == live::Result::SUCCESS);

    // The service's verdicts.
    Bytes unknown = MakeChange(7, 0, 1, "");
    WriteLittleEndian<uint32_t>(unknown, 0x0E, 0x80070525);
    CheckResult("a request for a gamertag the service does not know starts", live::RequestFriendByGamertag(0, "Nobody"), live::Result::SUCCESS);
    QueueItems(&rig, rig.first.userId, 0, {unknown});
    rig.Run(Milliseconds(6000));
    CheckResult("and ends as a user who is not there", live::GetGamertagRequestResult(0), live::Result::NOT_IN_LIST);
    Bytes blocked = MakeChange(7, 0, 1, "");
    WriteLittleEndian<uint32_t>(blocked, 0x0E, 0x80152003);
    CheckResult("a request the service refuses with a code of its own starts", live::RequestFriendByGamertag(0, "Blocker"), live::Result::SUCCESS);
    QueueItems(&rig, rig.first.userId, 0, {blocked});
    rig.Run(Milliseconds(6000));
    Check("and ends with that code", live::GetGamertagRequestResult(0) == live::Result::SERVICE_FAILED && live::GetServiceCode() == 0x80152003);
    CheckResult("a request under way when the title signs out", live::RequestFriendByGamertag(0, "Leaver"), live::Result::SUCCESS);
    live::SignOut();
    Check("ends as not signed in",
          live::GetGamertagRequestResult(0) == live::Result::NOT_SIGNED_IN && TakePortEvents().find("13@0:not signed in") != std::string::npos);
    CheckState("the user signs in again", rig.SignInFirst(), SignInState::SIGNED_IN);
    CheckResult("and watches the list again", live::WatchFriends(0), live::Result::SUCCESS);
    rig.Run(Milliseconds(6000));
    static_cast<void>(TakePortEvents());
    CheckResult("a request the service never reports on starts", live::RequestFriendByGamertag(0, "Silent"), live::Result::SUCCESS);
    rig.Run(Milliseconds(59000));
    CheckResult("it runs for a minute", live::GetGamertagRequestResult(0), live::Result::RUNNING);
    CheckResult("a removal beside it starts", live::RemoveFriend(0, ALPHA), live::Result::SUCCESS);
    CheckResult("and ends", FinishChange(&rig, 0), live::Result::SUCCESS);
    Check("the request by gamertag still runs", live::GetGamertagRequestResult(0) == live::Result::RUNNING &&
                                                    TakePortEvents().find("13@") == std::string::npos);
    rig.Run(Milliseconds(1500));
    std::string ending = TakePortEvents();
    Check("and ends as timed out, told as an event", live::GetGamertagRequestResult(0) == live::Result::TIMED_OUT ? ending : "still running",
          "13@0:timed out");
}

// A full list refuses a request before anything is sent.
void TestFullFriendsList()
{
    Rig rig;
    simulated::ServiceUser &user = rig.service.users[rig.first.userId];
    user.friendsVersion = 3;
    for (uint64_t index = 0; index < live::MAX_FRIENDS; index++)
        user.friends.push_back(MakeServiceFriend(0x0009000000010000 + index, "Friend " + std::to_string(index), presence::FriendStatus::FRIEND));
    CheckState("a user with a hundred friends is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    std::array<live::Friend, live::MAX_FRIENDS> friends;
    Check("the list holds them all", live::GetFriends(0, friends), live::MAX_FRIENDS);
    CheckResult("one more request", live::RequestFriend(0, GAMMA), live::Result::TABLE_FULL);
    CheckResult("the list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    CheckResult("one more request by gamertag", live::RequestFriendByGamertag(0, "Gamma"), live::Result::TABLE_FULL);
    Check("neither sends anything", rig.service.messages.empty());
}

// Invitations: sent to the session the user's state names, answered by the friend, taken back; received, told once,
// acknowledged, answered.
void TestInvitations()
{
    Rig rig;
    GiveFriends(&rig);
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    CheckResult("the list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    live::UserState playing;
    playing.playing = true;
    playing.joinable = true;
    playing.session = JOINED_SESSION;
    CheckResult("the user's state names its session", live::SetUserState(0, playing), live::Result::SUCCESS);
    rig.Run(Milliseconds(200));
    static_cast<void>(TakeEvents());

    std::array<live::UserId, 3> wanted = {BETA, ALPHA, GAMMA};
    CheckResult("an invitation of a friend, a requester and a stranger starts", live::InviteFriends(0, JOINED_SESSION, wanted), live::Result::SUCCESS);
    Check("the friend shows as invited at once", ListFriends(0), "Alpha[invite sent] Beta[request received] ");
    CheckResult("the service takes it", FinishChange(&rig, 0), live::Result::SUCCESS);
    const Bytes &invite = rig.service.messages.back().whole;
    Check("it names the title, the session and the one friend",
          rig.service.messages.back().header.type == 0x3F2 && ReadLittleEndian<uint32_t>(invite, 0x28) == TITLE_ID &&
              std::memcmp(invite.data() + 0x2C, JOINED_SESSION.bytes.data(), 8) == 0 && ReadLittleEndian<uint16_t>(invite, 0x34) == 1 &&
              ReadLittleEndian<uint64_t>(invite, 0x36) == ALPHA);
    Check("the title is told of the list's change and of the change's end", TakePortEvents(), "7@0:success 9@0:success");
    size_t messages = rig.service.messages.size();
    CheckResult("an invitation of nobody who is a friend succeeds", live::InviteFriends(0, JOINED_SESSION, std::span(wanted).first(1)), live::Result::SUCCESS);
    Check("without a message, and its end is told at once", rig.service.messages.size() == messages && TakePortEvents() == "9@0:success" &&
                                                                live::GetFriendsRequestResult(0) == live::Result::SUCCESS);
    QueueItems(&rig, rig.first.userId, 4, {MakeAnswerItem(ALPHA, 1)});
    rig.Run(Milliseconds(6000));
    Check("the friend's acceptance shows in the list", ListFriends(0), "Alpha[invite sent,invite accepted] Beta[request received] ");
    static_cast<void>(TakePortEvents());
    CheckResult("the invitations are taken back", live::RevokeInvites(0, JOINED_SESSION, {}), live::Result::SUCCESS);
    Check("the service takes it, for every invitation of the user",
          FinishChange(&rig, 0) == live::Result::SUCCESS && rig.service.messages.back().header.type == 0x3F3 &&
              ReadLittleEndian<uint16_t>(rig.service.messages.back().whole, 0x30) == 0);
    Check("and the friend's marks are gone", ListFriends(0), "Beta[request received] Alpha[] ");
    static_cast<void>(TakePortEvents());

    // An invitation from the friend, to this title.
    std::array<uint8_t, 8> theirSession = {0x81, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38};
    uint32_t friendState = presence::STATE_ONLINE | presence::STATE_PLAYING;
    QueueItems(&rig, rig.first.userId, 2, {MakePresenceItem(ALPHA, TITLE_ID, friendState, std::array<uint8_t, 8>{}, "")});
    rig.Run(Milliseconds(6000));
    static_cast<void>(TakePortEvents());
    QueueItems(&rig, rig.first.userId, 3, {MakeInviteItem(ALPHA, theirSession, TITLE_ID, 0x01DC5A0000001111)}, true);
    rig.Run(Milliseconds(6000));
    Check("an invitation from the friend shows in the list, first", ListFriends(0), "Alpha[online,playing,invite received] Beta[request received] ");
    Check("the title is told of the change and of the invitation, once", TakePortEvents(), "7@0:success 8@0:success");
    std::array<live::Friend, live::MAX_FRIENDS> friends;
    static_cast<void>(live::GetFriends(0, friends));
    Check("the entry has the invitation's session, title and time",
          friends[0].session.bytes == theirSession && friends[0].titleId == TITLE_ID && friends[0].inviteTime == 0x01DC5A0000001111);
    Check("the notifications: a request, an invitation, a new invitation", live::GetNotifications(0),
          live::NOTIFICATION_FRIEND_REQUEST | live::NOTIFICATION_INVITE | live::NOTIFICATION_NEW_INVITE);
    live::AcknowledgeNewInvite(0);
    Check("acknowledged, the invitation still waits", live::GetNotifications(0), live::NOTIFICATION_FRIEND_REQUEST | live::NOTIFICATION_INVITE);
    rig.Run(Milliseconds(6000));
    Check("and is not told again", TakePortEvents(), "");
    CheckResult("the invitation is accepted", live::AnswerInvite(0, ALPHA, live::InviteAnswer::ACCEPT), live::Result::SUCCESS);
    const Bytes &answer = (FinishChange(&rig, 0), rig.service.messages.back().whole);
    Check("the service takes the answer: the inviter, the invitation's session, yes",
          live::GetFriendsRequestResult(0) == live::Result::SUCCESS && rig.service.messages.back().header.type == 0x3F4 &&
              ReadLittleEndian<uint64_t>(answer, 0x28) == ALPHA && std::memcmp(answer.data() + 0x30, theirSession.data(), 8) == 0 &&
              ReadLittleEndian<uint16_t>(answer, 0x38) == 1);
    Check("no record of it is written: the invitation was to this title", cacheWriteCounts[8], 0);
    Check("the invitation is answered", ListFriends(0) == "Beta[request received] Alpha[online,playing] " &&
                                            live::GetNotifications(0) == live::NOTIFICATION_FRIEND_REQUEST);
    messages = rig.service.messages.size();
    CheckResult("a second answer has nothing to answer", live::AnswerInvite(0, ALPHA, live::InviteAnswer::DECLINE), live::Result::SUCCESS);
    CheckResult("an answer for a user who is not in the list", live::AnswerInvite(0, GAMMA, live::InviteAnswer::DECLINE), live::Result::NOT_IN_LIST);
    Check("neither sends a message", rig.service.messages.size(), messages);
    static_cast<void>(TakePortEvents());

    // A second invitation, declined.
    QueueItems(&rig, rig.first.userId, 3, {MakeInviteItem(ALPHA, theirSession, TITLE_ID, 0x01DC5A0000002222)}, true);
    rig.Run(Milliseconds(6000));
    Check("a later invitation is told as well", TakePortEvents(), "7@0:success 8@0:success");
    CheckResult("it is declined", live::AnswerInvite(0, ALPHA, live::InviteAnswer::DECLINE), live::Result::SUCCESS);
    Check("the service takes the answer: no", FinishChange(&rig, 0) == live::Result::SUCCESS &&
                                                  ReadLittleEndian<uint16_t>(rig.service.messages.back().whole, 0x38) == 0);

    // An invitation whose inviter is seen in another session before it is answered has ended: nothing is sent.
    QueueItems(&rig, rig.first.userId, 3, {MakeInviteItem(ALPHA, theirSession, TITLE_ID, 0x01DC5A0000003333)}, true);
    rig.Run(Milliseconds(6000));
    std::array<uint8_t, 8> otherSession = {0x81, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48};
    QueueItems(&rig, rig.first.userId, 2, {MakePresenceItem(ALPHA, TITLE_ID, friendState, otherSession, "")});
    rig.Run(Milliseconds(6000));
    Check("an inviter seen in another session than the invitation's has no invitation standing", ListFriends(0),
          "Beta[request received] Alpha[online,playing] ");
    messages = rig.service.messages.size();
    CheckResult("declining it succeeds", live::AnswerInvite(0, ALPHA, live::InviteAnswer::DECLINE), live::Result::SUCCESS);
    Check("and sends the inviter nothing", rig.service.messages.size(), messages);
    static_cast<void>(TakePortEvents());

    // The inviter's side: the friend's answer marks the entry, and the title is told that the list changed.
    CheckResult("the friend is invited again", live::InviteFriends(0, JOINED_SESSION, wanted), live::Result::SUCCESS);
    CheckResult("the service takes it", FinishChange(&rig, 0), live::Result::SUCCESS);
    static_cast<void>(TakePortEvents());
    QueueItems(&rig, rig.first.userId, 4, {MakeAnswerItem(ALPHA, 0)});
    rig.Run(Milliseconds(6000));
    Check("the friend's decline shows in the list, beside the invitation", ListFriends(0),
          "Beta[request received] Alpha[online,playing,invite sent,invite rejected] ");
    Check("and the title is told of the list's change", TakePortEvents(), "7@0:success");
    CheckResult("the friend is invited once more", live::InviteFriends(0, JOINED_SESSION, wanted), live::Result::SUCCESS);
    CheckResult("the service takes it", FinishChange(&rig, 0), live::Result::SUCCESS);
    Check("which clears the decline's mark", ListFriends(0), "Alpha[online,playing,invite sent] Beta[request received] ");
    QueueItems(&rig, rig.first.userId, 4, {MakeAnswerItem(ALPHA, 1)});
    rig.Run(Milliseconds(6000));
    static_cast<void>(TakePortEvents());
    Check("the friend's acceptance shows", ListFriends(0), "Alpha[online,playing,invite sent,invite accepted] Beta[request received] ");
    // The friend joins: seen in the user's own session, the friend has no invitation marks left.
    QueueItems(&rig, rig.first.userId, 2, {MakePresenceItem(ALPHA, TITLE_ID, friendState, JOINED_SESSION.bytes, "")});
    rig.Run(Milliseconds(6000));
    Check("a friend seen in the user's own session loses the invitation's marks, the acceptance included", ListFriends(0),
          "Beta[request received] Alpha[online,playing] ");
    Check("and the title is told of the list's change", TakePortEvents(), "7@0:success");

    // The user's invitations end when the user's state names no session.
    CheckResult("the friend is invited again", live::InviteFriends(0, JOINED_SESSION, wanted), live::Result::SUCCESS);
    CheckResult("the service takes it", FinishChange(&rig, 0), live::Result::SUCCESS);
    CheckResult("the user leaves the session", live::SetUserState(0, live::UserState{}), live::Result::SUCCESS);
    rig.Run(Milliseconds(200));
    Check("which ends the invitation", ListFriends(0), "Beta[request received] Alpha[online,playing] ");
}

// An invitation is told while the list is not watched, from the service's count of the user's invitations.
void TestInvitationUnwatched()
{
    Rig rig;
    GiveFriends(&rig);
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    rig.Run(Milliseconds(6000));
    static_cast<void>(TakeEvents());
    Check("nothing waits at first", live::GetNotifications(0), 0);
    std::array<uint8_t, 8> theirSession = {0x81, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38};
    QueueItems(&rig, rig.first.userId, 3, {MakeInviteItem(ALPHA, theirSession, TITLE_ID, 0x01DC5A0000001111)}, true);
    rig.Run(Milliseconds(6000));
    Check("an invitation that arrives is told without the list", TakePortEvents(), "8@0:success");
    Check("and waits as a notification", live::GetNotifications(0), live::NOTIFICATION_INVITE | live::NOTIFICATION_NEW_INVITE);
    Check("nothing was fetched", rig.service.messages.empty());
    rig.Run(Milliseconds(6000));
    Check("it is told once", TakePortEvents(), "");
    live::AcknowledgeNewInvite(0);
    Check("acknowledged, it still waits", live::GetNotifications(0), live::NOTIFICATION_INVITE);
}

// An invitation to another title: its acceptance writes the record that title reads at its start, before the answer
// is sent and outside the lock; a record that cannot be written stops the answer.
void TestAcceptedInvitation()
{
    Rig rig;
    GiveFriends(&rig);
    live::AcceptedInvite taken{};
    Check("no accepted invitation before any was accepted", !live::TakeAcceptedInvite(&taken));
    live::SignInOptions options;
    options.players[0].user = rig.first.userId;
    options.players[1].user = rig.second.userId;
    options.players[3].guestOfPort = 1;
    CheckResult("two users and a guest sign in", rig.Start(options), live::Result::SUCCESS);
    CheckState("they are signed in", rig.Settle(), SignInState::SIGNED_IN);
    CheckResult("the first user's list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    std::array<uint8_t, 8> theirSession = {0x81, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48};
    uint32_t friendState = presence::STATE_ONLINE | presence::STATE_PLAYING | presence::STATE_JOINABLE;
    QueueItems(&rig, rig.first.userId, 2, {MakePresenceItem(ALPHA, OTHER_TITLE_ID, friendState, std::array<uint8_t, 8>{}, "race")});
    rig.Run(Milliseconds(6000));
    QueueItems(&rig, rig.first.userId, 3, {MakeInviteItem(ALPHA, theirSession, OTHER_TITLE_ID, 0x01DC5A0000003333)}, true);
    rig.Run(Milliseconds(6000));
    Check("an invitation to another title waits", ListFriends(0), "Alpha[online,playing,joinable,invite received] Beta[request received] ");
    static_cast<void>(TakeEvents());

    size_t messages = rig.service.messages.size();
    cacheWritesFail = true;
    CheckResult("with a disk that refuses the record the acceptance fails", live::AnswerInvite(0, ALPHA, live::InviteAnswer::ACCEPT), live::Result::FAILED);
    Check("nothing is sent and the invitation stands", rig.service.messages.size() == messages &&
                                                           ListFriends(0) == "Alpha[online,playing,joinable,invite received] Beta[request received] ");
    cacheWritesFail = false;
    uint64_t acceptTime = rig.world.environment.systemTime;
    lockedCacheCallCount = 0;
    CheckResult("the acceptance starts", live::AnswerInvite(0, ALPHA, live::InviteAnswer::ACCEPT), live::Result::SUCCESS);
    Check("the record was written in the call, without the lock", cacheWriteCounts[8] == 2 && lockedCacheCallCount == 0);
    Check("the service takes the answer", FinishChange(&rig, 0) == live::Result::SUCCESS && rig.service.messages.back().header.type == 0x3F4);
    Check("the running title finds no invitation for itself", !live::TakeAcceptedInvite(&taken));

    // The player starts the other title, on the same console.
    live::Shutdown();
    rig.world.console.title.titleId = OTHER_TITLE_ID;
    rig.world.environment.systemTime += 60ull * 10'000'000;
    Check("the title the invitation is for takes it at its start", live::TakeAcceptedInvite(&taken));
    Check("the user who accepted and the time", taken.acceptedBy == rig.first.userId && taken.acceptTime == acceptTime);
    Check("the inviting friend as the list showed it: id, gamertag, state, session, title, title data",
          taken.inviter.id == ALPHA && std::string(taken.inviter.gamertag.data()) == "Alpha" && taken.inviter.online && taken.inviter.playing &&
              taken.inviter.joinable && taken.inviter.inviteReceived && taken.inviter.session.bytes == theirSession &&
              taken.inviter.titleId == OTHER_TITLE_ID && taken.inviter.inviteTime == 0x01DC5A0000003333 && taken.inviter.stateDataBytes == 4 &&
              std::memcmp(taken.inviter.stateData.data(), "race", 4) == 0);
    Check("who was signed in on each port then", taken.users == std::array<live::UserId, 4>{rig.first.userId, rig.second.userId, 0, rig.second.userId} &&
                                                     taken.guestNumbers == std::array<uint8_t, 4>{0, 0, 0, 1});
    Check("once", !live::TakeAcceptedInvite(&taken));
}

// The mute list: read from the sign-in, changed through the service, and written to the hard disk after each change.
void TestMutedUsers()
{
    Rig rig;
    GiveFriends(&rig);
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    rig.Run(Milliseconds(300));
    static_cast<void>(TakeEvents());
    std::array<live::UserId, live::MAX_MUTED_USERS> muted;
    Check("the sign-in's muted user", live::GetMutedUsers(0, muted) == 1 && muted[0] == 0x0009000000000201);
    int writes = cacheWriteCounts[4];
    CheckResult("a mute starts without the list being watched", live::MuteUser(0, GAMMA), live::Result::SUCCESS);
    Check("the service takes it", FinishChange(&rig, 0) == live::Result::SUCCESS && rig.service.messages.back().header.type == 0x3F0);
    Check("the user is muted", live::GetMutedUsers(0, muted) == 2 && muted[1] == GAMMA);
    Check("the title is told that the lists are there, of the change's end and of the changed list", TakePortEvents(),
          "7@0:success 9@0:success 7@0:success");
    static_cast<void>(rig.Frame());
    Check("and the mute list is written to the hard disk", cacheWriteCounts[4], writes + 1);
    std::array<uint64_t, 4> users = {rig.first.userId, 0, 0, 0};
    auto friends = std::make_unique<std::array<presence::CachedFriends, 4>>();
    auto stored = std::make_unique<std::array<presence::CachedMutedUsers, 4>>();
    presence::LoadCachedLists(rig.world.tickets, rig.world.console.identity.hardDiskKey, users, *friends, *stored);
    Check("with a version one above the service's and both users", (*stored)[0].version == 3 && (*stored)[0].count == 2 && (*stored)[0].users[1] == GAMMA);
    CheckResult("the end of the mute", live::UnmuteUser(0, 0x0009000000000201), live::Result::SUCCESS);
    Check("is taken by the service", FinishChange(&rig, 0) == live::Result::SUCCESS && rig.service.messages.back().header.type == 0x3F1);
    Check("and leaves the other user muted", live::GetMutedUsers(0, muted) == 1 && muted[0] == GAMMA);
    CheckResult("muting oneself", live::MuteUser(0, rig.first.userId), live::Result::INVALID_ARGUMENT);
}

// The lists on the hard disk: a sign-in names the versions the disk holds, a list the service leaves out is the one
// from the disk, a list the service sends is written, a watched list is written when the watching ends and when the
// sign-in ends, and none of it happens under the lock.
void TestListsOnDisk()
{
    Rig rig;
    GiveFriends(&rig);
    lockedCacheCallCount = 0;
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    Check("the first sign-in names no version", rig.service.seen.back().friendsVersion == 0 && rig.service.seen.back().muteVersion == 0);
    static_cast<void>(rig.Frame());
    Check("the lists the service sent are written once the title is signed in", cacheWriteCounts[3] == 1 && cacheWriteCounts[4] == 1);
    std::array<uint64_t, 4> users = {rig.first.userId, 0, 0, 0};
    auto friends = std::make_unique<std::array<presence::CachedFriends, 4>>();
    auto muted = std::make_unique<std::array<presence::CachedMutedUsers, 4>>();
    presence::LoadCachedLists(rig.world.tickets, rig.world.console.identity.hardDiskKey, users, *friends, *muted);
    Check("as the service sent them", (*friends)[0].version == 5 && (*friends)[0].count == 2 && (*friends)[0].friends[0].userId == ALPHA &&
                                          (*friends)[0].friends[1].status == presence::FriendStatus::REQUEST_RECEIVED && (*muted)[0].version == 2 &&
                                          (*muted)[0].count == 1);
    rig.Run(Milliseconds(2000));
    Check("further frames write nothing", cacheWriteCounts[3] == 1 && cacheWriteCounts[4] == 1);

    // A second sign-in: the service leaves both lists out.
    live::SignOut();
    Check("a sign-out of a list that was not watched writes nothing", cacheWriteCounts[3], 1);
    rig.service.users[rig.first.userId].friends.clear();
    rig.service.users[rig.first.userId].mutedUsers.clear();
    CheckState("the user signs in again", rig.SignInFirst(), SignInState::SIGNED_IN);
    Check("the second sign-in names the versions the disk holds", rig.service.seen.back().friendsVersion == 5 && rig.service.seen.back().muteVersion == 2);
    static_cast<void>(rig.Frame());
    Check("the lists the service left out are the ones from the disk", ListFriends(0) == "Beta[request received] Alpha[] ");
    std::array<live::UserId, 4> mutedUsers;
    Check("the muted user as well", live::GetMutedUsers(0, mutedUsers) == 1 && mutedUsers[0] == 0x0009000000000201);
    Check("and nothing is written", cacheWriteCounts[3] == 1 && cacheWriteCounts[4] == 1);

    // A watched list that changes is written when the watching ends.
    CheckResult("the list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    QueueItems(&rig, rig.first.userId, 1, {MakeChange(6, GAMMA, 3, "Gamma")});
    rig.Run(Milliseconds(6000));
    Check("a change reaches the list", ListFriends(0), "Beta[request received] Alpha[] Gamma[] ");
    Check("while it is watched nothing is written", cacheWriteCounts[3], 1);
    live::StopWatchingFriends(0);
    Check("the end of the watching writes nothing by itself", cacheWriteCounts[3], 1);
    static_cast<void>(rig.Frame());
    Check("the next step writes the list", cacheWriteCounts[3], 2);
    presence::LoadCachedLists(rig.world.tickets, rig.world.console.identity.hardDiskKey, users, *friends, *muted);
    Check("with the version one above the sign-in's and the new friend", (*friends)[0].version == 6 && (*friends)[0].count == 3);
    static_cast<void>(rig.Frame());
    Check("once", cacheWriteCounts[3], 2);

    // A list with an entry the service has not confirmed as gone is stored without a version.
    CheckResult("the list is watched again", live::WatchFriends(0), live::Result::SUCCESS);
    CheckResult("a friend is removed", live::RemoveFriend(0, ALPHA), live::Result::SUCCESS);
    CheckResult("the service takes the removal", FinishChange(&rig, 0), live::Result::SUCCESS);
    live::SignOut();
    Check("the sign-out writes the watched list", cacheWriteCounts[3], 3);
    presence::LoadCachedLists(rig.world.tickets, rig.world.console.identity.hardDiskKey, users, *friends, *muted);
    Check("without a version, for the removed friend's entry is still held", (*friends)[0].version == 0 && (*friends)[0].count == 2);
    simulated::ServiceUser &user = rig.service.users[rig.first.userId];
    user.friendsVersion = 7;
    user.friends = {MakeServiceFriend(BETA, "Beta", presence::FriendStatus::REQUEST_RECEIVED),
                    MakeServiceFriend(GAMMA, "Gamma", presence::FriendStatus::FRIEND)};
    CheckState("the user signs in a third time", rig.SignInFirst(), SignInState::SIGNED_IN);
    Check("the sign-in names no friends version, and the mute list's", rig.service.seen.back().friendsVersion == 0 && rig.service.seen.back().muteVersion == 2);
    static_cast<void>(rig.Frame());
    Check("the list is the service's", ListFriends(0), "Beta[request received] Gamma[] ");
    Check("and is written again", cacheWriteCounts[3], 4);

    // The service drops the console while a list is watched.
    CheckResult("the list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    QueueItems(&rig, rig.first.userId, 1, {MakeChange(8, ALPHA, 3, "Alpha")});
    rig.Run(Milliseconds(6000));
    rig.world.gateway.SendDelete(gateway::DELETE_REASON_CLOSED);
    rig.Run(Milliseconds(300));
    Check("a sign-in that ends by itself writes the watched list as well", live::GetSignInState() == SignInState::FAILED && cacheWriteCounts[3] == 5);
    Check("no file was read or written with the lock held", lockedCacheCallCount, 0);
    std::array<live::Friend, 4> none;
    Check("after the sign-in's end there is no list", live::GetFriends(0, none), 0);
}

// Frames with a watched list, an idle statistics client and nothing in the queues make no heap allocation, and
// neither does a frame that fetches a queue's item or takes a change.
void TestSteadyFriends()
{
    Rig rig;
    GiveFriends(&rig);
    live::SignInOptions options;
    options.players[0].user = rig.first.userId;
    options.statistics = true;
    CheckResult("the sign-in starts", rig.Start(options), live::Result::SUCCESS);
    CheckState("the user is signed in", rig.Settle(), SignInState::SIGNED_IN);
    CheckResult("the list is watched", live::WatchFriends(0), live::Result::SUCCESS);
    rig.Run(Milliseconds(6000));
    size_t seen = rig.world.gateway.packets.size();
    while (rig.world.gateway.packets.size() == seen)
        static_cast<void>(rig.Frame());
    rig.Run(Milliseconds(300));
    static_cast<void>(TakeEvents());
    std::array<live::Friend, live::MAX_FRIENDS> friends;
    size_t allocations = 0;
    for (int frame = 0; frame < 40; frame++) {
        size_t before = allocationCount;
        static_cast<void>(live::Update());
        static_cast<void>(live::GetFriends(0, friends));
        static_cast<void>(live::GetNotifications(0));
        static_cast<void>(live::GetStatisticsRequestResult());
        allocations += allocationCount - before;
        rig.world.Advance(FRAME);
    }
    Check("forty frames with a watched list make no heap allocation", allocations, 0);
    // A change, taken by the service while the datagrams are held in a buffer of the wire's.
    rig.wire.holds = true;
    size_t before = allocationCount;
    live::Result started = live::RequestFriend(0, GAMMA);
    for (int frame = 0; frame < 5; frame++) {
        static_cast<void>(live::Update());
        rig.world.Advance(FRAME);
    }
    size_t changeAllocations = allocationCount - before;
    Check("a change's start and the frames that send it make none", started == live::Result::SUCCESS && changeAllocations == 0 && rig.wire.heldCount > 0);
    rig.wire.holds = false;
    Check("the counter counts", allocationCount > 0);
}

// --- Messages

// The simulated clock's time as a message's sent time: seconds since 2003.
uint32_t GetMessageSeconds()
{
    return static_cast<uint32_t>(START_TIME / 10'000'000 - 12'685'852'800);
}

// A text message the service gives an inbox.
simulated::StoredMessage MakeTextMessage(Rig *rig, uint64_t sender, std::string_view gamertag, std::string_view text)
{
    simulated::StoredMessage message;
    message.sender = sender;
    message.seconds = rig->inboxes.nextSeconds++;
    message.id = rig->inboxes.nextId++;
    message.flags = messages::FLAG_TEXT;
    message.titleId = 0x584B0064;
    message.minutes = 60;
    message.type = messages::TYPE_TITLE;
    message.gamertag = gamertag;
    message.details.resize(messages::TEXT_DETAILS_BYTES);
    message.details.resize(messages::BuildTextDetails(text, 1, message.details));
    return message;
}

// Runs frames until the user's request has ended, 40 seconds at most; returns its result.
live::Result FinishMessages(Rig *rig)
{
    for (int frame = 0; frame < 400 && live::GetMessagesRequestResult(0) == live::Result::RUNNING; frame++)
        static_cast<void>(rig->Frame());
    return live::GetMessagesRequestResult(0);
}

live::Result FinishInbox(Rig *rig)
{
    for (int frame = 0; frame < 400 && live::GetInboxResult(0) == live::Result::RUNNING; frame++)
        static_cast<void>(rig->Frame());
    return live::GetInboxResult(0);
}

// The inbox as text: "id gamertag kind text|voice read" for each message.
std::string DescribeInbox()
{
    std::array<live::Message, live::MAX_MESSAGES> messages;
    std::string list;
    for (const live::Message &message : std::span(messages).first(live::GetMessages(0, messages))) {
        list += std::to_string(message.id) + " " + message.gamertag.data() + " " + std::to_string(static_cast<int>(message.kind));
        list += std::string(message.hasText ? " text" : "") + (message.hasVoice ? " voice" : "") + (message.read ? " read" : "") + "\n";
    }
    return list;
}

// Takes the waiting events; returns how many of kind there were for port 0.
int CountEvents(live::EventKind kind)
{
    int count = 0;
    live::Event event;
    while (live::NextEvent(&event))
        count += event.kind == kind && event.port == 0 ? 1 : 0;
    return count;
}

// A user's inbox watched, read, answered, marked and emptied, and a message that arrives meanwhile.
void TestMessages()
{
    Rig rig;
    rig.inboxes.nextSeconds = GetMessageSeconds();
    const uint64_t user = rig.first.userId;
    std::vector<simulated::StoredMessage> &inbox = rig.inboxes.inboxes[user];
    inbox.push_back(MakeTextMessage(&rig, rig.second.userId, "Second", "hello \xE2\x82\xAC"));
    inbox.push_back(MakeTextMessage(&rig, rig.second.userId, "Second", "over"));
    inbox.back().minutes = 0;
    inbox.push_back(MakeTextMessage(&rig, rig.locked.userId, "Locked", ""));
    inbox.back().type = messages::TYPE_INVITE;
    inbox.back().flags = 0;
    CheckResult("messages before any sign-in", live::WatchMessages(0), live::Result::NOT_SIGNED_IN);
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    CheckResult("the message service comes with the sign-in", live::GetServiceStatus(live::Service::MESSAGES), live::Result::SUCCESS);
    CheckResult("a port without a user", live::WatchMessages(1), live::Result::NOT_SIGNED_IN);
    CheckResult("a port that does not exist", live::WatchMessages(4), live::Result::INVALID_ARGUMENT);
    static_cast<void>(TakeEvents());
    CheckResult("the inbox is watched", live::WatchMessages(0), live::Result::SUCCESS);
    // The clock goes past the message of no minutes.
    CheckResult("and fetched", FinishInbox(&rig), live::Result::SUCCESS);
    rig.Run(Milliseconds(5000));
    Check("the newest message first, without the expired one", DescribeInbox(), "3 Locked 2\n1 Second 0 text\n");
    Check("one event says so", CountEvents(live::EventKind::MESSAGES_CHANGED), 1);

    std::array<char, live::MESSAGE_TEXT_BYTES> text;
    CheckResult("the text of a message without one", live::StartReadMessageText(0, 3), live::Result::INVALID_ARGUMENT);
    CheckResult("of one that is not in the inbox", live::StartReadMessageText(0, 9), live::Result::NOT_IN_LIST);
    Check("there is no text before it is fetched", !live::GetMessageText(0, 1, text));
    CheckResult("the text is asked for", live::StartReadMessageText(0, 1), live::Result::SUCCESS);
    CheckResult("one request at a time", live::DeleteMessage(0, 1), live::Result::BUSY);
    CheckResult("the text is fetched", FinishMessages(&rig), live::Result::SUCCESS);
    Check("one event says so", CountEvents(live::EventKind::MESSAGES_REQUEST_DONE), 1);
    Check("the text", live::GetMessageText(0, 1, text) ? text.data() : "none", "hello \xE2\x82\xAC");
    Check("a short buffer cuts it before a character", live::GetMessageText(0, 1, std::span(text).first(9)) ? text.data() : "none", "hello ");
    Check("it is not another message's text", !live::GetMessageText(0, 3, text));
    Check("the message is marked as read", live::MarkMessageRead(0, 1) == live::Result::SUCCESS && FinishMessages(&rig) == live::Result::SUCCESS);
    Check("in the inbox", DescribeInbox(), "3 Locked 2\n1 Second 0 text read\n");
    Check("marked again nothing runs", live::MarkMessageRead(0, 1) == live::Result::SUCCESS && live::GetMessagesRequestResult(0) == live::Result::SUCCESS);

    // A message arrives: the gateway says so in a pulse reply, and the inbox is fetched again.
    inbox.push_back(MakeTextMessage(&rig, rig.second.userId, "Second", "news"));
    static_cast<void>(TakeEvents());
    Bytes notifications;
    Append<uint64_t>(&notifications, user);
    Append<uint32_t>(&notifications, 3 | 3 << 2 | 2 << 8);
    for (uint32_t id : {4, 3, 1})
        Append<uint32_t>(&notifications, id);
    Append<uint32_t>(&notifications, 0);
    rig.world.gateway.pulseNotifications = notifications;
    rig.Run(Milliseconds(40'000));
    rig.world.gateway.pulseNotifications.clear();
    Check("a message that arrived", DescribeInbox(), "4 Second 0 text\n3 Locked 2\n1 Second 0 text read\n");
    Check("is told once", CountEvents(live::EventKind::MESSAGES_CHANGED), 1);

    Check("a message is deleted", live::DeleteMessage(0, 4) == live::Result::SUCCESS && FinishMessages(&rig) == live::Result::SUCCESS);
    Check("from the inbox and at the service", DescribeInbox() == "3 Locked 2\n1 Second 0 text read\n" && inbox.size() == 3);

    const std::array<live::UserId, 2> recipients = {rig.second.userId, simulated::UNKNOWN_USER};
    CheckResult("a text to two users", live::SendTextMessage(0, recipients, "hi"), live::Result::SUCCESS);
    CheckResult("a recipient while it runs", live::GetMessageSendResult(0, 0), live::Result::RUNNING);
    CheckResult("is sent", FinishMessages(&rig), live::Result::SUCCESS);
    CheckResult("the first has it", live::GetMessageSendResult(0, 0), live::Result::SUCCESS);
    CheckResult("the second does not exist", live::GetMessageSendResult(0, 1), live::Result::SERVICE_FAILED);
    CheckResult("there is no third", live::GetMessageSendResult(0, 2), live::Result::INVALID_ARGUMENT);
    const std::vector<simulated::StoredMessage> &received = rig.inboxes.inboxes[rig.second.userId];
    Check("as the running title's text in the console's language", received.size() == 1 && received[0].titleId == TITLE_ID &&
                                                                       received[0].gamertag == "Player One" && received[0].details.back() == std::byte{0} &&
                                                                       received[0].details[received[0].details.size() - 4] == std::byte{3});
    const std::array<live::UserId, 1> self = {user};
    CheckResult("a text to oneself", live::SendTextMessage(0, self, "hi"), live::Result::INVALID_ARGUMENT);
    CheckResult("a text without recipients", live::SendTextMessage(0, {}, "hi"), live::Result::INVALID_ARGUMENT);
    CheckResult("a text that is not UTF-8", live::SendTextMessage(0, recipients, "\xFF"), live::Result::INVALID_ARGUMENT);
    CheckResult("the last request's result stays", live::GetMessagesRequestResult(0), live::Result::SUCCESS);

    live::StopWatchingMessages(0);
    Check("no longer watched, the inbox stays", DescribeInbox(), "3 Locked 2\n1 Second 0 text read\n");
}

// Requests the service refuses, does not answer or a sign-out ends.
void TestMessageFailures()
{
    Rig rig;
    rig.inboxes.nextSeconds = GetMessageSeconds();
    rig.inboxes.inboxes[rig.first.userId].push_back(MakeTextMessage(&rig, rig.second.userId, "Second", "hello"));
    CheckState("the user is signed in", rig.SignInFirst(), SignInState::SIGNED_IN);
    rig.inboxes.status = 500;
    static_cast<void>(live::WatchMessages(0));
    CheckResult("an inbox the service does not give", FinishInbox(&rig), live::Result::SERVICE_FAILED);
    rig.inboxes.status = 200;
    static_cast<void>(live::WatchMessages(0));
    CheckResult("is fetched at the next call", FinishInbox(&rig), live::Result::SUCCESS);
    rig.inboxes.inboxes[rig.first.userId].clear();
    static_cast<void>(live::DeleteMessage(0, 1));
    CheckResult("a message the service no longer has", FinishMessages(&rig), live::Result::NOT_IN_LIST);
    const std::array<live::UserId, 1> recipient = {rig.second.userId};
    static_cast<void>(TakeEvents());
    rig.server.silent = true;
    CheckResult("a text to a service that does not answer", live::SendTextMessage(0, recipient, "hi"), live::Result::SUCCESS);
    rig.Run(Milliseconds(1000));
    live::SignOut();
    CheckResult("ends with the sign-out", live::GetMessagesRequestResult(0), live::Result::NOT_SIGNED_IN);
    CheckResult("for its recipient as well", live::GetMessageSendResult(0, 0), live::Result::NOT_SIGNED_IN);
    Check("and its event", CountEvents(live::EventKind::MESSAGES_REQUEST_DONE), 1);
    Check("the inbox is empty and says why", DescribeInbox().empty() && live::GetInboxResult(0) == live::Result::NOT_SIGNED_IN);
}

void TestMessagesRefused()
{
    Rig rig;
    const std::array<live::UserId, 1> recipient = {rig.second.userId};
    rig.world.servers.serviceRules[logon::SERVICE_MESSAGING] = simulated::ServiceRule{.result = 0x80151101};
    CheckState("a sign-in stands without the message service", rig.SignInFirst(), SignInState::SIGNED_IN);
    CheckResult("the inbox says so", live::WatchMessages(0), live::Result::SERVICE_NOT_GRANTED);
    CheckResult("and a text", live::SendTextMessage(0, recipient, "hi"), live::Result::SERVICE_NOT_GRANTED);
}

// --- Leaderboards

constexpr uint32_t BOARD = 7;

live::Statistic MakeInteger32(uint16_t number, int32_t value)
{
    return live::Statistic{number, live::StatisticKind::INTEGER_32, value, 0};
}

live::Statistic MakeInteger64(uint16_t number, int64_t value)
{
    return live::Statistic{number, live::StatisticKind::INTEGER_64, value, 0};
}

live::Statistic MakeReal(uint16_t number, double value)
{
    return live::Statistic{number, live::StatisticKind::REAL, 0, value};
}

// Runs frames until the statistics request has ended, 40 seconds at most; returns its result.
live::Result FinishStatistics(Rig *rig)
{
    for (int frame = 0; frame < 400 && live::GetStatisticsRequestResult() == live::Result::RUNNING; frame++)
        static_cast<void>(rig->Frame());
    return live::GetStatisticsRequestResult();
}

// A rig whose first user is signed in with the statistics service.
SignInState SignInWithStatistics(Rig *rig)
{
    live::SignInOptions options;
    options.players[0].user = rig->first.userId;
    options.statistics = true;
    if (rig->Start(options) != live::Result::SUCCESS)
        return live::GetSignInState();
    return rig->Settle();
}

std::string DescribeStatistic(const live::Statistic &statistic)
{
    char text[64];
    switch (statistic.kind) {
    case live::StatisticKind::NONE:
        std::snprintf(text, sizeof(text), "%u:none", static_cast<unsigned>(statistic.number));
        break;
    case live::StatisticKind::INTEGER_32:
        std::snprintf(text, sizeof(text), "%u:i32 %lld", static_cast<unsigned>(statistic.number), static_cast<long long>(statistic.integer));
        break;
    case live::StatisticKind::INTEGER_64:
        std::snprintf(text, sizeof(text), "%u:i64 %lld", static_cast<unsigned>(statistic.number), static_cast<long long>(statistic.integer));
        break;
    case live::StatisticKind::REAL:
        std::snprintf(text, sizeof(text), "%u:real %.2f", static_cast<unsigned>(statistic.number), statistic.real);
        break;
    }
    return text;
}

// Writes, reads and a reset: what each sends, what a read gives back in the title's buffer, and the refusals.
void TestStatistics()
{
    Rig rig;
    std::array<live::Statistic, 3> values = {MakeInteger64(live::STATISTIC_RATING, 1500), MakeInteger32(1, -12), MakeReal(2, 3.25)};
    live::StatisticEntry entry{rig.first.userId, BOARD, values};
    std::array<std::byte, 512> reply;
    live::Statistic read;
    CheckResult("a write before any sign-in", live::StartWriteStatistics(std::span(&entry, 1)), live::Result::NOT_SIGNED_IN);
    Check("the other requests as well",
          live::StartReadStatistics(std::span(&entry, 1), reply) == live::Result::NOT_SIGNED_IN &&
              live::StartReadLeaderboard({}) == live::Result::NOT_SIGNED_IN &&
              live::StartResetStatistics(rig.first.userId, BOARD) == live::Result::NOT_SIGNED_IN);
    Check("nothing to read and no request's result", !live::GetReadStatistic(0, 0, &read) && live::GetStatisticsRequestResult() == live::Result::SUCCESS &&
                                                         live::GetLeaderboardRowCount() == 0 && live::GetLeaderboardSize() == 0);

    CheckState("the user is signed in, with the statistics service", SignInWithStatistics(&rig), SignInState::SIGNED_IN);
    CheckResult("the service is granted", live::GetServiceStatus(live::Service::STATISTICS), live::Result::SUCCESS);
    static_cast<void>(TakeEvents());
    CheckResult("a write of no entry", live::StartWriteStatistics({}), live::Result::INVALID_ARGUMENT);
    std::array<live::StatisticEntry, live::MAX_ENTRIES_IN_WRITE + 1> tooMany;
    tooMany.fill(entry);
    CheckResult("of more entries than a write takes", live::StartWriteStatistics(tooMany), live::Result::INVALID_ARGUMENT);
    std::array<live::Statistic, live::MAX_STATISTICS_IN_ENTRY + 1> tooManyValues;
    tooManyValues.fill(MakeInteger32(3, 1));
    live::StatisticEntry wide{rig.first.userId, BOARD, tooManyValues};
    CheckResult("of more values than an entry takes", live::StartWriteStatistics(std::span(&wide, 1)), live::Result::INVALID_ARGUMENT);
    live::Statistic kindless{4, live::StatisticKind::NONE, 0, 0};
    live::StatisticEntry invalid{rig.first.userId, BOARD, std::span(&kindless, 1)};
    CheckResult("of a value without a kind", live::StartWriteStatistics(std::span(&invalid, 1)), live::Result::INVALID_ARGUMENT);
    wide.statistics = std::span(tooManyValues).first(live::MAX_STATISTICS_IN_ENTRY);
    tooMany.fill(wide);
    CheckResult("of more bytes than one message holds", live::StartWriteStatistics(std::span(tooMany).first(live::MAX_ENTRIES_IN_WRITE)),
                live::Result::TOO_LARGE);
    Check("none of them reached the service or left an event", rig.boards.seen.empty() && TakeEvents().empty());

    CheckResult("a write starts", live::StartWriteStatistics(std::span(&entry, 1)), live::Result::SUCCESS);
    CheckResult("and is under way", live::GetStatisticsRequestResult(), live::Result::RUNNING);
    CheckResult("a second request meanwhile", live::StartResetStatistics(rig.first.userId, BOARD), live::Result::BUSY);
    CheckResult("the service takes it", FinishStatistics(&rig), live::Result::SUCCESS);
    Check("the title is told of its end", TakeEvents(), "10:success");
    Check("the service got the entry: the title, the user, the board, three values",
          rig.boards.seen.size() == 1 && rig.boards.seen[0].path == statistics::WRITE_PATH &&
              Dump(std::span(rig.boards.seen[0].body).first(20)) == "6400534d" "0200000000000900" "07000000" "03000000");
    Check("each with its number, its kind and its value", Dump(std::span(rig.boards.seen[0].body).subspan(20)),
          "feff" "02" "dc05000000000000" "0100" "01" "f4ffffff" "0200" "03" "0000000000000a40");

    std::array<live::Statistic, 4> wanted = {MakeInteger32(2, 0), MakeInteger32(9, 0), MakeInteger32(live::STATISTIC_RATING, 0), MakeInteger32(1, 0)};
    std::array<live::StatisticEntry, 2> asked = {live::StatisticEntry{rig.first.userId, BOARD, wanted},
                                                 live::StatisticEntry{rig.second.userId, BOARD, std::span(wanted).first(1)}};
    Check("the reply to a read of four and one numbers needs 256 + 2 x 12 + 5 x 11 bytes", live::GetStatisticsReplyBytes(asked), 335);
    Check("a read of no entry needs none", live::GetStatisticsReplyBytes({}), 0);
    CheckResult("a read of no entry", live::StartReadStatistics({}, reply), live::Result::INVALID_ARGUMENT);
    rig.boards.reverseStats = true;
    CheckResult("a read of two users starts", live::StartReadStatistics(asked, reply), live::Result::SUCCESS);
    Check("its values cannot be read while it runs", !live::GetReadStatistic(0, 0, &read));
    CheckResult("the service answers", FinishStatistics(&rig), live::Result::SUCCESS);
    Check("the title is told", TakeEvents(), "10:success");
    std::string values0;
    for (size_t index = 0; index < wanted.size(); index++)
        values0 += (live::GetReadStatistic(0, index, &read) ? DescribeStatistic(read) : "missing") + " ";
    Check("the first user's values, by the place of each number in the request, whatever order the service sent them in", values0,
          "2:real 3.25 9:none 65534:i64 1500 1:i32 -12 ");
    Check("the second user has no such value", live::GetReadStatistic(1, 0, &read) && DescribeStatistic(read) == "2:none");
    // What the service sends for a value decides: no type is no value, a typed zero is a value of 0.
    rig.boards.entries[{TITLE_ID, BOARD, rig.second.userId}].stats[2] = simulated::StoredStat{1, Bytes(4)};
    CheckResult("a read of a value the service holds as a typed zero",
                live::StartReadStatistics(asked, reply) == live::Result::SUCCESS ? FinishStatistics(&rig) : live::Result::FAILED, live::Result::SUCCESS);
    Check("gives a value of 0, of the type the service sent", live::GetReadStatistic(1, 0, &read) && DescribeStatistic(read) == "2:i32 0");
    Check("beside the first user's value that does not exist", live::GetReadStatistic(0, 1, &read) && DescribeStatistic(read) == "9:none");
    static_cast<void>(TakeEvents());
    Check("a place that does not exist", !live::GetReadStatistic(1, 1, &read) && !live::GetReadStatistic(2, 0, &read));
    Check("the reply lies in the title's buffer", ReadLittleEndian<uint64_t>(reply, 0), rig.first.userId);
    rig.boards.reverseStats = false;
    std::array<std::byte, 16> small;
    CheckResult("a read into a buffer that is too small starts", live::StartReadStatistics(asked, small), live::Result::SUCCESS);
    CheckResult("and fails", FinishStatistics(&rig), live::Result::FAILED);
    Check("with nothing to read", !live::GetReadStatistic(0, 0, &read) && TakeEvents() == "10:failed");

    CheckResult("a reset of the user's entry starts", live::StartResetStatistics(rig.first.userId, BOARD), live::Result::SUCCESS);
    Check("the service takes it", FinishStatistics(&rig) == live::Result::SUCCESS && rig.boards.seen.back().path == statistics::RESET_PATH &&
                                      Dump(rig.boards.seen.back().body) == "6400534d" "0200000000000900" "07000000");
    Check("a read's values are gone with the next request", !live::GetReadStatistic(0, 0, &read));
    CheckResult("a read after the reset", live::StartReadStatistics(asked, reply) == live::Result::SUCCESS ? FinishStatistics(&rig) : live::Result::FAILED,
                live::Result::SUCCESS);
    Check("finds the entry gone", live::GetReadStatistic(0, 2, &read) && DescribeStatistic(read) == "65534:none");
    static_cast<void>(TakeEvents());

    // The service's failures, and a request the sign-in's end cuts short.
    rig.boards.extraHeaders = {"X-Err: 80159004"};
    CheckResult("a write the service refuses starts", live::StartWriteStatistics(std::span(&entry, 1)), live::Result::SUCCESS);
    Check("and ends with the service's code", FinishStatistics(&rig) == live::Result::SERVICE_FAILED && live::GetServiceCode() == 0x80159004 &&
                                                  TakeEvents() == "10:the service failed");
    rig.boards.extraHeaders.clear();
    rig.server.silent = true;
    CheckResult("a write to a service that does not answer starts", live::StartWriteStatistics(std::span(&entry, 1)), live::Result::SUCCESS);
    rig.Run(Milliseconds(31000));
    CheckResult("and ends when its connection does not open", live::GetStatisticsRequestResult(), live::Result::SERVICE_UNREACHABLE);
    static_cast<void>(TakeEvents());
    CheckResult("another one starts", live::StartWriteStatistics(std::span(&entry, 1)), live::Result::SUCCESS);
    live::SignOut();
    Check("the sign-out ends it", live::GetStatisticsRequestResult() == live::Result::NOT_SIGNED_IN && TakeEvents() == "1:success 10:not signed in");
    rig.server.silent = false;

    // A sign-in that did not ask for the service.
    CheckState("the user signs in without the statistics service", rig.SignInFirst(), SignInState::SIGNED_IN);
    CheckResult("the service is not granted", live::GetServiceStatus(live::Service::STATISTICS), live::Result::SERVICE_NOT_GRANTED);
    CheckResult("and a write says so", live::StartWriteStatistics(std::span(&entry, 1)), live::Result::SERVICE_NOT_GRANTED);
    CheckResult("a second one as well: none is under way", live::StartWriteStatistics(std::span(&entry, 1)), live::Result::SERVICE_NOT_GRANTED);
}

// A board's pages: rows in the order of the ranks, each with its user, rating and gamertag and the further values
// asked for, from a rank on or from a user's entry.
void TestLeaderboard()
{
    Rig rig;
    CheckState("the user is signed in, with the statistics service", SignInWithStatistics(&rig), SignInState::SIGNED_IN);
    std::array<live::Statistic, 2> firstValues = {MakeInteger64(live::STATISTIC_RATING, 1500), MakeInteger32(1, 12)};
    std::array<live::Statistic, 2> secondValues = {MakeInteger64(live::STATISTIC_RATING, 2100), MakeInteger32(1, 40)};
    std::array<live::StatisticEntry, 2> entries = {live::StatisticEntry{rig.first.userId, BOARD, firstValues},
                                                   live::StatisticEntry{rig.second.userId, BOARD, secondValues}};
    CheckResult("two users' ratings are written", live::StartWriteStatistics(entries) == live::Result::SUCCESS ? FinishStatistics(&rig) : live::Result::FAILED,
                live::Result::SUCCESS);
    static_cast<void>(TakeEvents());

    std::array<uint16_t, 2> numbers = {1, live::STATISTIC_RANK};
    std::array<std::byte, 1024> reply;
    live::LeaderboardOptions options;
    options.leaderboard = BOARD;
    options.statisticNumbers = numbers;
    options.replyBuffer = reply;
    Check("a page of ten rows with two further values needs 268 + 10 x (102 + 2 x 11) bytes", live::GetLeaderboardReplyBytes(10, 2), 1508);
    options.maximumRows = 0;
    CheckResult("a page of no row", live::StartReadLeaderboard(options), live::Result::INVALID_ARGUMENT);
    options.maximumRows = live::MAX_LEADERBOARD_ROWS + 1;
    CheckResult("of more rows than a page has", live::StartReadLeaderboard(options), live::Result::INVALID_ARGUMENT);
    options.maximumRows = 5;
    CheckResult("a page from the first rank starts", live::StartReadLeaderboard(options), live::Result::SUCCESS);
    Check("it has no rows while it runs", live::GetLeaderboardRowCount(), 0);
    CheckResult("the service answers", FinishStatistics(&rig), live::Result::SUCCESS);
    Check("the title is told", TakeEvents(), "10:success");
    Check("the service got the board, the first rank, the page's size and the numbers",
          rig.boards.seen.back().path == statistics::ENUMERATE_PATH &&
              Dump(rig.boards.seen.back().body) == "6400534d" "07000000" "0100000000000000" "00" "05000000" "02000000" "0100" "ffff");
    Check("the page has two rows of a board of two", live::GetLeaderboardRowCount() == 2 && live::GetLeaderboardSize() == 2);
    live::LeaderboardRow row{};
    Check("the first row is the higher rating's", live::GetLeaderboardRow(0, &row) && row.user == rig.second.userId && row.rank == 1 && row.rating == 2100 &&
                                                      std::string(row.gamertag.data()) == "Second");
    Check("the second row", live::GetLeaderboardRow(1, &row) && row.user == rig.first.userId && row.rank == 2 && row.rating == 1500 &&
                                std::string(row.gamertag.data()) == "Player One");
    Check("a row the page does not have", !live::GetLeaderboardRow(2, &row));
    live::Statistic value;
    Check("a row's further value", live::GetLeaderboardStatistic(0, 0, &value) && DescribeStatistic(value) == "1:i32 40");
    Check("the rank asked for as a value is the row's own", live::GetLeaderboardStatistic(1, 1, &value) && DescribeStatistic(value) == "65535:i32 2");
    Check("the second row's first value", live::GetLeaderboardStatistic(1, 0, &value) && DescribeStatistic(value) == "1:i32 12");
    Check("a value the row does not have", !live::GetLeaderboardStatistic(0, 2, &value) && !live::GetLeaderboardStatistic(2, 0, &value));

    options.aroundUser = rig.first.userId;
    options.statisticNumbers = {};
    options.maximumRows = 1;
    CheckResult("a page from a user's entry", live::StartReadLeaderboard(options) == live::Result::SUCCESS ? FinishStatistics(&rig) : live::Result::FAILED,
                live::Result::SUCCESS);
    Check("names the user and not a rank", Dump(std::span(rig.boards.seen.back().body).subspan(8, 9)), "0200000000000900" "01");
    Check("and starts at that user", live::GetLeaderboardRowCount() == 1 && live::GetLeaderboardSize() == 2 && live::GetLeaderboardRow(0, &row) &&
                                         row.user == rig.first.userId && row.rank == 2);
    options.aroundUser = 0;
    options.firstRank = 5;
    CheckResult("a page beyond the board's end", live::StartReadLeaderboard(options) == live::Result::SUCCESS ? FinishStatistics(&rig) : live::Result::FAILED,
                live::Result::SUCCESS);
    Check("has no row", live::GetLeaderboardRowCount() == 0 && live::GetLeaderboardSize() == 2 && !live::GetLeaderboardRow(0, &row));
    std::array<std::byte, 20> small;
    options.firstRank = 1;
    options.replyBuffer = small;
    live::Result started = live::StartReadLeaderboard(options);
    CheckResult("a page into a buffer that is too small", started == live::Result::SUCCESS ? FinishStatistics(&rig) : live::Result::SUCCESS,
                live::Result::FAILED);
    Check("has no row", live::GetLeaderboardRowCount(), 0);
}

// --- The C API

void NoteCCheck(const char *name, int passed)
{
    Check(name, passed != 0);
}

void RunCFrame()
{
    activeRig->CarryDatagrams();
    activeRig->world.RunService();
    activeRig->world.Advance(FRAME);
}

// The C API says what the C++ API says (c_checks.c).
void TestCApi()
{
    Rig rig;
    size_t before = static_cast<size_t>(checks);
    RunCChecks(NoteCCheck, RunCFrame);
    Check("the C checks ran", static_cast<size_t>(checks) - before >= 25);
    uint32_t playingFlags = presence::MakeStateFlags(presence::STATE_ONLINE | presence::STATE_PLAYING, 1);
    Check("the user's state set from C reached the gateway",
          Contains(ListStates(rig.world.gateway, 0), FormatUserId(rig.locked.userId) + " state=" + Hex(playingFlags) + " data=lobby"));
}

// The C API of the sessions says what the C++ API says (c_checks.c).
void TestCSessions()
{
    Rig rig;
    rig.AddOtherConsole(JOINED_SESSION, JOINED_KEY);
    rig.other->qualityData = ToBytes("simulated host");
    rig.world.environment.microsecondStep = 500;
    size_t before = static_cast<size_t>(checks);
    RunCSessionChecks(NoteCCheck, RunCFrame, reinterpret_cast<const unsigned char *>(rig.other->address.data()), JOINED_SESSION.bytes.data(),
                      JOINED_KEY.bytes.data());
    Check("the C checks of the sessions ran", static_cast<size_t>(checks) - before >= 35);
    auto updated = std::find_if(rig.matches.seen.begin(), rig.matches.seen.end(), [](const simulated::SeenMatchMessage &message) {
        return message.path == matchmaking::HOST_PATH && message.slots.publicOpen == 6;
    });
    Check("the service got the update made from C: its slots and its one attribute",
          updated != rig.matches.seen.end() && DescribeSlots(updated->slots) == "6/2 public, 0/0 private" &&
              DescribeAttributes(updated->attributes) == "0x00000001=12 ");
    auto searched = std::find_if(rig.matches.seen.begin(), rig.matches.seen.end(), [](const simulated::SeenMatchMessage &message) {
        return message.path == matchmaking::SEARCH_PATH && message.procedureIndex == 2;
    });
    Check("and the search made from C: its query and its parameter",
          searched != rig.matches.seen.end() && DescribeAttributes(searched->attributes) == "0x00000000=5 ");
    Check("the other console got the key exchange and the goodbye", rig.other->initiatorMessages == 1 && rig.other->deleteReasons.size() == 1);
}

// The C API of the friends and of the leaderboards says what the C++ API says (c_checks.c).
void TestCFriends()
{
    {
        Rig rig;
        GiveFriends(&rig);
        size_t before = static_cast<size_t>(checks);
        RunCFriendChecks(NoteCCheck, RunCFrame, ALPHA, BETA, GAMMA);
        Check("the C checks of the friends ran", static_cast<size_t>(checks) - before >= 20);
        Check("the service got the changes made from C: a request, a decline, an invitation, a removal, a mute and its end",
              ListMessageTypes(rig, 0), "3EC 3EF 3F2 3ED 3F0 3F1 ");
    }
    Rig rig;
    size_t before = static_cast<size_t>(checks);
    RunCStatisticsChecks(NoteCCheck, RunCFrame);
    Check("the C checks of the leaderboards ran", static_cast<size_t>(checks) - before >= 20);
    Check("the service got the requests made from C: a write, a read, a page and a reset", rig.boards.seen.size(), 4);
}

void TestCMessages()
{
    Rig rig;
    rig.inboxes.nextSeconds = GetMessageSeconds();
    rig.inboxes.inboxes[rig.first.userId].push_back(MakeTextMessage(&rig, rig.second.userId, "Second", "hello"));
    size_t before = static_cast<size_t>(checks);
    RunCMessageChecks(NoteCCheck, RunCFrame, rig.second.userId);
    Check("the C checks of the messages ran", static_cast<size_t>(checks) - before >= 10);
    Check("the text sent from C arrived", rig.inboxes.inboxes[rig.second.userId].size(), 1);
}

// --- A service's registration interface

// A service's RSA key pair of 2048 bits made for this test alone, and a public key of 1024 bits.
constexpr char REGISTRATION_PUBLIC_KEY[] = R"(-----BEGIN PUBLIC KEY-----
MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAp1SBjrP0sp+j2AWJ8/U4
MDC0ZH/PGD8vSga+vRx8AVSHsCOz7iQx+8UOgqy8f5XZ8EuYCBOm2cG9Mdi9vy+M
nk5ci6AlPGH+Cp4rU/YvO2B9W/9vXFrTJa24jN5YoWW2j4FOs43aYXspXFPC4fZ7
3r2vi7zsL7O3FhwaQTGI2iFacRRnQcgXKVqGZrfa7sP8rABcedi7YfaK6kR4XtEK
ozg5qDDnh+svW/QQHFgeGQYLsUeycXk503+jO3dQHqdg7F9E43x77/ajfRcDtB4E
agHEMbtbzl1SHCxQJWUUmrZ+w7Z4g8VgVFTdeAvm+kmHyprJv1/jr8lV5D99t7e/
cwIDAQAB
-----END PUBLIC KEY-----
)";
constexpr char REGISTRATION_PRIVATE_KEY[] = R"(-----BEGIN RSA PRIVATE KEY-----
MIIEowIBAAKCAQEAp1SBjrP0sp+j2AWJ8/U4MDC0ZH/PGD8vSga+vRx8AVSHsCOz
7iQx+8UOgqy8f5XZ8EuYCBOm2cG9Mdi9vy+Mnk5ci6AlPGH+Cp4rU/YvO2B9W/9v
XFrTJa24jN5YoWW2j4FOs43aYXspXFPC4fZ73r2vi7zsL7O3FhwaQTGI2iFacRRn
QcgXKVqGZrfa7sP8rABcedi7YfaK6kR4XtEKozg5qDDnh+svW/QQHFgeGQYLsUey
cXk503+jO3dQHqdg7F9E43x77/ajfRcDtB4EagHEMbtbzl1SHCxQJWUUmrZ+w7Z4
g8VgVFTdeAvm+kmHyprJv1/jr8lV5D99t7e/cwIDAQABAoIBADacBUZZ47/SCupq
8Flei+5qTs1HywI6SMgriF92pt/WQwxQsp3DUU6+QpySHFi1QrHCMgVcyITjzkew
2UhGj+lwYJKu+sgIoRy8/x4BR+vkczUtmZ32BFgVKJhMzncqF1khVdqSrpVG2TpJ
Gd6eD1Ij7OE5kImG6Pc9x7HEJUoutgVNH3QLthF1RoiGngRN56eSFvXDHqFSwUB7
6ixBmBHpBJdIXu1RseJOF9TavVBz0gJsMUNpRTL6SPslM3aZzxT7keKjrgD10QKZ
WQBuTt4ZB6KUF9/wVjLx2jtjhAwlyC79pdIXH2+83zk/BcFpQRBN2Xd3c4exmdej
6fv1LOECgYEA3faKW/LDsmsoWVdvdzA+83OzRfdoRvZ5r79h07Ub75w9LQvIE6ee
kVdobUXmMlMQOuEYJ8Rf4OwNICV2swzcCdNwA1t+hIC0mRpM7LzJcbLx9HTAQR5l
9ukQCc9EA4X/tx/kUIbzCEcNxZFcUSnCgvTJjsnZBanUwjxWVXHS6tMCgYEAwP1G
gwJUWfTxvaFW2ozIgYuJdZ4LgMvq8MfgF4ioX2Hokaxb06V/99DHk1B/n5+3rcbj
quzvfwXFZfEwfQruylT4Ms0BO30rDGK/zRV29/TXW07YTgc5W6COCE9YghQo0q2Y
fdg+sw3g4laU4drPB+2z3GrzPbbNcAPiRIP5tOECgYAofHnMP8G2X5lignJQeTpi
Sa5firs4hmi3x97eMODBmewGtWlvPFnOBPWFSQSuFTyWoMw5JLagXi4euPanvia8
nBaIZj3ziU5nxsZVQDI2TP+ZKVqQBi1vFh/YyjeLtPtpuaV5ksPttJgse1EtdMKI
BIJnSyYMxGeMblkJCNQCBQKBgQCT6sx7p3JtjG8osBt44UTg/ck6zAr3CdSl/hyF
DSo4CTwPQzMSkhv2HiCJib534xwOZo2jOX0LN6ony2glvxZtIBkoHrbeGL7A/IMT
tmr7+76Abnsduy28S9/xAJfPA5KSf5mMgwzzgiSmdkQgo+vgoNEllRegapclTuTD
LQBcIQKBgHjnM1+H6qd4YaoEzmTd4gkqwnLz+sv5xCH5hjvxTMR0jf7dEl2ptd6v
Vahie3B1/SbyE6ewrot6vGqr4O8iyyQX9PY0OiTk+6/NjZPXfAlxltpyz34QaQYL
9RfeOPsQMZC9yi9OwVYKZiSnhb8MzET38g8BI6zq0jMXLY7/pai3
-----END RSA PRIVATE KEY-----
)";
constexpr char SHORT_PUBLIC_KEY[] = R"(-----BEGIN PUBLIC KEY-----
MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQDZEcx3hh7qauEkI+OM+dfFNMxm
9bmAHQsbdlgZasHi3G7XKXo8CluZL02d4cAZD8NTdnlZmZlfY9l6BR5c9LP8DM/s
mWcovHIBwdqzsMb1DeFfPwk00ZPO9C4IY2iWQKlMykYKZzhXG1f9HXV4B13hZdlQ
wx9HgqGOFnYjGmkWhQIDAQAB
-----END PUBLIC KEY-----
)";

// What the host of the registration interface was sent and what it answers, in the place of the live area's exchange
// with a host. The exchange runs on the request's thread: the mutex guards these.
std::mutex exchangeMutex;
std::vector<std::string> exchangeRequests;
std::vector<std::string> exchangeHosts;
live::Result exchangeResult = live::Result::SUCCESS;
std::string exchangeReply = "HTTP/1.1 200 OK\r\n";
std::atomic<bool> isExchangeHeld{false};  // the exchange does not return while this is set
bool randomBytesFail = false;
std::atomic<int> cancelledExchangeCount{0};  // exchanges that ended because their request was cancelled

// A random number for Mbed TLS's private-key operation in this test.
int FillTestRandom(void *, unsigned char *output, size_t length)
{
    static std::mt19937 generator(12345);
    for (size_t index = 0; index < length; index++)
        output[index] = static_cast<unsigned char>(generator());
    return 0;
}

// The value of a member of a request's JSON body, without its quotes.
std::string GetBodyMember(const std::string &request, const std::string &name)
{
    size_t body = request.find("\r\n\r\n");
    size_t start = request.find("\"" + name + "\":\"", body);
    if (body == std::string::npos || start == std::string::npos)
        return "";
    start += name.size() + 4;
    return request.substr(start, request.find('"', start) - start);
}

Bytes DecodeBase64(const std::string &text)
{
    Bytes bytes(text.size());
    size_t size = 0;
    if (!crypto::base64::Decode(text, bytes, &size))
        failures++;
    bytes.resize(size);
    return bytes;
}

// What the service reads in a request: the body's key opened with the service's private key (RSA-OAEP with SHA-256
// and no label), and the data opened with that key and the body's nonce. Empty when anything does not open.
std::string OpenSealedRequest(const std::string &request)
{
    Bytes sealedKey = DecodeBase64(GetBodyMember(request, "key"));
    Bytes nonce = DecodeBase64(GetBodyMember(request, "iv"));
    Bytes data = DecodeBase64(GetBodyMember(request, "data"));
    if (sealedKey.size() != 256 || nonce.size() != crypto::cipher::GCM_NONCE_BYTES || data.size() < crypto::cipher::GCM_TAG_BYTES)
        return "";
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    std::string opened;
    std::array<unsigned char, 256> messageKey{};
    size_t messageKeyBytes = 0;
    if (mbedtls_pk_parse_key(&key, reinterpret_cast<const unsigned char *>(REGISTRATION_PRIVATE_KEY), sizeof(REGISTRATION_PRIVATE_KEY), nullptr, 0,
                             FillTestRandom, nullptr) == 0 &&
        mbedtls_rsa_set_padding(mbedtls_pk_rsa(key), MBEDTLS_RSA_PKCS_V21, MBEDTLS_MD_SHA256) == 0 &&
        mbedtls_rsa_rsaes_oaep_decrypt(mbedtls_pk_rsa(key), FillTestRandom, nullptr, nullptr, 0, &messageKeyBytes,
                                       reinterpret_cast<const unsigned char *>(sealedKey.data()), messageKey.data(), messageKey.size()) == 0 &&
        messageKeyBytes == crypto::cipher::AES_256_KEY_BYTES) {
        Bytes plaintext(data.size() - crypto::cipher::GCM_TAG_BYTES);
        std::span<const std::byte, crypto::cipher::AES_256_KEY_BYTES> keySpan(reinterpret_cast<const std::byte *>(messageKey.data()),
                                                                                crypto::cipher::AES_256_KEY_BYTES);
        std::span<const std::byte, crypto::cipher::GCM_NONCE_BYTES> nonceSpan(nonce.data(), crypto::cipher::GCM_NONCE_BYTES);
        if (crypto::cipher::OpenAESGCM(keySpan, nonceSpan, {}, data, plaintext))
            opened.assign(reinterpret_cast<const char *>(plaintext.data()), plaintext.size());
    }
    mbedtls_pk_free(&key);
    return opened;
}

live::RegistrationService MakeRegistrationService()
{
    live::RegistrationService service;
    service.host = "register.example.org";
    service.port = 8080;
    service.path = "/console";
    service.publicKey = std::as_bytes(std::span(REGISTRATION_PUBLIC_KEY));
    return service;
}

// Runs frames until the registration request has ended, a minute at most; returns the events of those frames.
std::string SettleRegistration(Rig *rig)
{
    std::string events;
    for (int frame = 0; frame < 6000 && live::GetRegistrationRequestResult() == live::Result::RUNNING; frame++) {
        static_cast<void>(rig->Frame());
        events += TakeEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return events;
}

std::string LastExchangeRequest()
{
    std::lock_guard lock(exchangeMutex);
    return exchangeRequests.empty() ? "" : exchangeRequests.back();
}

// The three requests of a service's sealed registration interface: each is one POST whose body opens, with the
// service's private key, to exactly its plaintext; every request has a key and a nonce of its own; the result is the
// reply's status; one request runs at a time; and no log line holds a key, an address or a value of the console.
void TestRegistration()
{
    const std::string registrationEvent = std::to_string(static_cast<int>(EventKind::REGISTRATION_REQUEST_DONE)) + ":";
    Rig rig;
    live::SetLogLevel(live::LogLevel::STEPS);
    exchangeRequests.clear();
    exchangeHosts.clear();
    exchangeResult = live::Result::SUCCESS;
    exchangeReply = "HTTP/1.1 200 OK\r\n";
    // The console's values as its EEPROM holds them: the serial number, the hard-disk key and the online key still
    // wrapped, in hexadecimal, and the address. The key the sign-in presents is the online key unwrapped.
    const std::string wrappedKey = crypto::hash::FormatDigestHex(rig.world.console.identity.storedOnlineKey);
    Check("the stored online key is not the key the sign-in presents", wrappedKey != "707172737475767778797a7b7c7d7e7f" && wrappedKey.size() == 32);
    const std::string facts = "{\"serial_number\":\"123456789012\",\"hdd_key\":\"0102030405060708090a0b0c0d0e0f10\","
                              "\"online_key\":\"" + wrappedKey + "\",\"mac_address\":\"00:50:f2:";
    char address[16];
    const std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> ethernet = rig.world.network.GetEthernetAddress();
    std::snprintf(address, sizeof(address), "%02x:%02x:%02x", static_cast<unsigned>(ethernet[3]), static_cast<unsigned>(ethernet[4]),
                  static_cast<unsigned>(ethernet[5]));
    const std::string console = facts + address + "\"";

    // The console's registration with a registration key.
    live::ConsoleRegistration registration;
    registration.service = MakeRegistrationService();
    registration.registrationKey = "ABCD-EFGH-1234";
    CheckResult("a console registration starts", live::StartConsoleRegistration(registration), live::Result::SUCCESS);
    CheckResult("its state is under way", live::GetRegistrationRequestResult(), live::Result::RUNNING);
    std::string events = SettleRegistration(&rig);
    CheckResult("the service's 200 is success", live::GetRegistrationRequestResult(), live::Result::SUCCESS);
    Check("with one event and the status", events == registrationEvent + live::DescribeResult(live::Result::SUCCESS) &&
                                               live::GetRegistrationRequestStatus() == 200);
    std::string first = LastExchangeRequest();
    Check("the request went to the service's host and port", exchangeHosts.size() == 1 && exchangeHosts[0] == "register.example.org:8080");
    size_t bodyStart = first.find("\r\n\r\n") + 4;
    Check("its head", first.substr(0, bodyStart),
          "POST /console HTTP/1.1\r\nHost: register.example.org:8080\r\nContent-Type: application/json\r\nContent-Length: " +
              std::to_string(first.size() - bodyStart) + "\r\nConnection: close\r\n\r\n");
    Check("its body is the envelope", first.compare(bodyStart, 14, "{\"v\":1,\"key\":\"") == 0 && first.back() == '}' &&
                                          GetBodyMember(first, "key").size() == 344 && GetBodyMember(first, "iv").size() == 16);
    Check("the sealed data opens to the console's values and the registration key", OpenSealedRequest(first),
          console + ",\"registration_key\":\"ABCD-EFGH-1234\"}");
    Check("no value of the console is in the request in the clear",
          first.find("0102030405060708") == std::string::npos && first.find(wrappedKey.substr(0, 16)) == std::string::npos &&
              first.find("123456789012") == std::string::npos && first.find("ABCD-EFGH") == std::string::npos);

    // A second registration: a gamertag and its recovery key, and a key and a nonce of its own.
    registration.registrationKey = {};
    registration.gamertag = "Player One";
    registration.recoveryKey = "RECOVER-99";
    CheckResult("a registration with a recovery key starts", live::StartConsoleRegistration(registration), live::Result::SUCCESS);
    static_cast<void>(SettleRegistration(&rig));
    std::string second = LastExchangeRequest();
    Check("it opens to the console's values, the gamertag and the recovery key", OpenSealedRequest(second),
          console + ",\"gamertag\":\"Player One\",\"recovery_key\":\"RECOVER-99\"}");
    Check("each request has a key, a nonce and so data of its own",
          GetBodyMember(first, "key") != GetBodyMember(second, "key") && GetBodyMember(first, "iv") != GetBodyMember(second, "iv") &&
              GetBodyMember(first, "data").substr(0, 40) != GetBodyMember(second, "data").substr(0, 40));
    registration.gamertag = {};
    registration.recoveryKey = {};
    CheckResult("a registration without a proof starts", live::StartConsoleRegistration(registration), live::Result::SUCCESS);
    static_cast<void>(SettleRegistration(&rig));
    Check("it opens to the console's values alone", OpenSealedRequest(LastExchangeRequest()), console + "}");

    // The two requests that come before a console is known: an address, with what JSON escapes, and a gamertag.
    live::RegistrationRequest request;
    request.service = MakeRegistrationService();
    request.service.port = 80;
    request.email = "a\"b\\c\td@example.com";
    CheckResult("a request for a registration starts", live::StartRegistrationRequest(request), live::Result::SUCCESS);
    events = SettleRegistration(&rig);
    Check("it ends with one event", events, registrationEvent + live::DescribeResult(live::Result::SUCCESS));
    Check("it opens to the address as a JSON string", OpenSealedRequest(LastExchangeRequest()), "{\"email\":\"a\\\"b\\\\c\\u0009d@example.com\"}");
    Check("the default port is not named in the Host line", LastExchangeRequest().find("Host: register.example.org\r\n") != std::string::npos);
    live::RecoveryKeyRequest recovery;
    recovery.service = MakeRegistrationService();
    recovery.gamertag = "Player One";
    CheckResult("a request for a recovery key starts", live::StartRecoveryKeyRequest(recovery), live::Result::SUCCESS);
    static_cast<void>(SettleRegistration(&rig));
    Check("it opens to the gamertag", OpenSealedRequest(LastExchangeRequest()), "{\"gamertag\":\"Player One\"}");

    // The reply's status is the result.
    struct StatusCase {
        const char *reply;
        live::Result result;
        uint32_t status;
    };
    const StatusCase statusCases[] = {
        {"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", live::Result::SUCCESS, 200},
        {"HTTP/1.0 200 OK\r\n", live::Result::SUCCESS, 200},
        {"HTTP/1.1 401 Unauthorized\r\n", live::Result::CONSOLE_KEYS_REFUSED, 401},
        {"HTTP/1.1 403 Forbidden\r\n", live::Result::KEY_REFUSED, 403},
        {"HTTP/1.1 422 Unprocessable Content\r\n", live::Result::FIELD_REFUSED, 422},
        {"HTTP/1.1 429 Too Many Requests\r\n", live::Result::THROTTLED, 429},
        {"HTTP/1.1 400 Bad Request\r\n", live::Result::SERVICE_FAILED, 400},
        {"HTTP/1.1 500 Internal Server Error\r\n", live::Result::SERVICE_FAILED, 500},
        {"HTTP/1.1 204\r\n", live::Result::SERVICE_FAILED, 204},
        {"hello\r\n", live::Result::INVALID_REPLY, 0},
        {"HTTP/1.1 2x0 OK\r\n", live::Result::INVALID_REPLY, 0},
        {"HTTP/1.1 200 OK", live::Result::INVALID_REPLY, 0},
    };
    for (const StatusCase &statusCase : statusCases) {
        exchangeReply = statusCase.reply;
        std::string name = statusCase.reply;
        name = name.substr(0, name.find('\r'));
        bool started = live::StartConsoleRegistration(registration) == live::Result::SUCCESS;
        events = SettleRegistration(&rig);
        Check("the reply \"" + name + "\"",
              std::string(started ? "" : "not started ") + live::DescribeResult(live::GetRegistrationRequestResult()) + " " +
                  std::to_string(live::GetRegistrationRequestStatus()) + " " + events,
              std::string(live::DescribeResult(statusCase.result)) + " " + std::to_string(statusCase.status) + " " + registrationEvent +
                  live::DescribeResult(statusCase.result));
    }
    exchangeReply = "HTTP/1.1 200 OK\r\n";
    for (live::Result transport : {live::Result::SERVICE_UNREACHABLE, live::Result::CONNECTION_LOST, live::Result::TIMED_OUT}) {
        exchangeResult = transport;
        bool started = live::StartRecoveryKeyRequest(recovery) == live::Result::SUCCESS;
        events = SettleRegistration(&rig);
        Check(std::string("an exchange that ends \"") + live::DescribeResult(transport) + "\"",
              started && live::GetRegistrationRequestResult() == transport && live::GetRegistrationRequestStatus() == 0 &&
                  events == registrationEvent + live::DescribeResult(transport));
    }
    exchangeResult = live::Result::SUCCESS;

    // What a request for a registration's reply says beside its status: the outcome, and for a request that came too
    // soon the seconds to wait. A reply that says nothing, or nothing known, is no failure.
    auto makeReply = [](const std::string &statusLine, const std::string &body) {
        return statusLine + "\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };
    const std::string ok = "HTTP/1.1 200 OK";
    const std::string tooMany = "HTTP/1.1 429 Too Many Requests";
    struct OutcomeCase {
        const char *name;
        std::string reply;
        live::Result result;
        live::RegistrationOutcome outcome;
        uint32_t retrySeconds;
    };
    using live::RegistrationOutcome;
    const OutcomeCase outcomeCases[] = {
        {"a key was sent", makeReply(ok, "{\"success\":true,\"result\":\"key-sent\"}"), live::Result::SUCCESS, RegistrationOutcome::KEY_SENT, 0},
        {"a key was sent again", makeReply(ok, "{\"success\":true,\"result\":\"key-resent\"}"), live::Result::SUCCESS,
         RegistrationOutcome::KEY_SENT_AGAIN, 0},
        {"the request waits for approval", makeReply(ok, "{\"success\":true,\"result\":\"requested\"}"), live::Result::SUCCESS,
         RegistrationOutcome::WAITING_FOR_APPROVAL, 0},
        {"a reply without a result", makeReply(ok, "{\"success\":true}"), live::Result::SUCCESS, RegistrationOutcome::UNKNOWN, 0},
        {"a result word that is not known", makeReply(ok, "{\"success\":true,\"result\":\"queued\"}"), live::Result::SUCCESS,
         RegistrationOutcome::UNKNOWN, 0},
        {"a result in other letters", makeReply(ok, "{\"success\":true,\"result\":\"KEY-SENT\"}"), live::Result::SUCCESS, RegistrationOutcome::UNKNOWN, 0},
        {"a result that is no text", makeReply(ok, "{\"success\":true,\"result\":5}"), live::Result::SUCCESS, RegistrationOutcome::UNKNOWN, 0},
        {"a status line alone", "HTTP/1.1 200 OK\r\n", live::Result::SUCCESS, RegistrationOutcome::UNKNOWN, 0},
        {"headers without a body", makeReply(ok, ""), live::Result::SUCCESS, RegistrationOutcome::UNKNOWN, 0},
        {"a body that is no JSON", makeReply(ok, "key-sent"), live::Result::SUCCESS, RegistrationOutcome::UNKNOWN, 0},
        {"a body that is cut short", makeReply(ok, "{\"success\":true,\"result\":\"key-se"), live::Result::SUCCESS, RegistrationOutcome::UNKNOWN, 0},
        {"a body that is an array", makeReply(ok, "[\"key-sent\"]"), live::Result::SUCCESS, RegistrationOutcome::UNKNOWN, 0},
        {"a body longer than what is kept", makeReply(ok, "{\"result\":\"key-sent\",\"note\":\"" + std::string(300, 'a') + "\"}"), live::Result::SUCCESS,
         RegistrationOutcome::UNKNOWN, 0},
        {"a chunked body", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n25\r\n{\"success\":true,\"result\":\"key-sent\"}\r\n0\r\n\r\n",
         live::Result::SUCCESS, RegistrationOutcome::KEY_SENT, 0},
        {"an error word with a success", makeReply(ok, "{\"success\":true,\"error\":\"wait\",\"retry_after\":42}"), live::Result::SUCCESS,
         RegistrationOutcome::UNKNOWN, 0},
        {"too soon with the seconds", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":42}"), live::Result::THROTTLED,
         RegistrationOutcome::TOO_SOON, 42},
        {"too soon without the seconds", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\"}"), live::Result::THROTTLED,
         RegistrationOutcome::TOO_SOON, 0},
        {"too soon with seconds below zero", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":-5}"), live::Result::THROTTLED,
         RegistrationOutcome::TOO_SOON, 0},
        {"too soon with zero seconds", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":0}"), live::Result::THROTTLED,
         RegistrationOutcome::TOO_SOON, 0},
        {"too soon with the most seconds", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":3600}"), live::Result::THROTTLED,
         RegistrationOutcome::TOO_SOON, 3600},
        {"too soon with more seconds than that", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":3601}"),
         live::Result::THROTTLED, RegistrationOutcome::TOO_SOON, 3600},
        {"too soon with huge seconds", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":99999999999999}"),
         live::Result::THROTTLED, RegistrationOutcome::TOO_SOON, 3600},
        {"too soon with seconds past 64 bits", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":1e30}"),
         live::Result::THROTTLED, RegistrationOutcome::TOO_SOON, 3600},
        {"too soon with a fraction", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":12.9}"), live::Result::THROTTLED,
         RegistrationOutcome::TOO_SOON, 12},
        {"too soon with seconds in a text", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":\"42\"}"),
         live::Result::THROTTLED, RegistrationOutcome::TOO_SOON, 0},
        {"too soon with seconds that are a word", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":\"soon\"}"),
         live::Result::THROTTLED, RegistrationOutcome::TOO_SOON, 0},
        {"too soon with seconds that are null", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":null}"),
         live::Result::THROTTLED, RegistrationOutcome::TOO_SOON, 0},
        {"too soon with seconds that are true", makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":true}"),
         live::Result::THROTTLED, RegistrationOutcome::TOO_SOON, 0},
        {"too many requests", makeReply(tooMany, "{\"success\":false,\"error\":\"limit\"}"), live::Result::THROTTLED, RegistrationOutcome::UNKNOWN, 0},
        {"too many requests with seconds", makeReply(tooMany, "{\"success\":false,\"error\":\"limit\",\"retry_after\":30}"), live::Result::THROTTLED,
         RegistrationOutcome::UNKNOWN, 0},
        {"too many requests without a body", "HTTP/1.1 429 Too Many Requests\r\n", live::Result::THROTTLED, RegistrationOutcome::UNKNOWN, 0},
        {"a refused field with a result", makeReply("HTTP/1.1 422 Unprocessable Content", "{\"success\":false,\"error\":\"field\",\"result\":\"key-sent\"}"),
         live::Result::FIELD_REFUSED, RegistrationOutcome::UNKNOWN, 0},
        {"a request the service could not read", makeReply("HTTP/1.1 400 Bad Request", "{\"success\":false,\"error\":\"unreadable\"}"),
         live::Result::SERVICE_FAILED, RegistrationOutcome::UNKNOWN, 0},
        {"a service that is not available", makeReply("HTTP/1.1 503 Service Unavailable", "{\"success\":false,\"error\":\"unavailable\"}"),
         live::Result::SERVICE_FAILED, RegistrationOutcome::UNKNOWN, 0},
    };
    request.email = "person@example.com";
    for (const OutcomeCase &outcomeCase : outcomeCases) {
        exchangeReply = outcomeCase.reply;
        bool started = live::StartRegistrationRequest(request) == live::Result::SUCCESS;
        bool unknownMeanwhile = live::GetRegistrationRequestOutcome() == RegistrationOutcome::UNKNOWN && live::GetRegistrationRetrySeconds() == 0;
        events = SettleRegistration(&rig);
        Check(std::string("a request's reply: ") + outcomeCase.name,
              std::string(started && unknownMeanwhile ? "" : "not started, or an outcome while it ran: ") +
                  live::DescribeResult(live::GetRegistrationRequestResult()) + ", " +
                  live::DescribeRegistrationOutcome(live::GetRegistrationRequestOutcome()) + ", " +
                  std::to_string(live::GetRegistrationRetrySeconds()) + " " + events,
              std::string(live::DescribeResult(outcomeCase.result)) + ", " + live::DescribeRegistrationOutcome(outcomeCase.outcome) + ", " +
                  std::to_string(outcomeCase.retrySeconds) + " " + registrationEvent + live::DescribeResult(outcomeCase.result));
    }
    // The C API reads the same, and the answer stays until the next request starts.
    exchangeReply = makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":42}");
    CheckResult("a request that comes too soon starts", live::StartRegistrationRequest(request), live::Result::SUCCESS);
    static_cast<void>(SettleRegistration(&rig));
    Check("the C API has the outcome and the seconds",
          xodk_live_get_registration_request_outcome() == XODK_LIVE_REGISTRATION_OUTCOME_TOO_SOON && xodk_live_get_registration_retry_seconds() == 42 &&
              xodk_live_get_registration_request_result() == XODK_LIVE_THROTTLED);
    Check("and asked again it answers the same",
          live::GetRegistrationRequestOutcome() == RegistrationOutcome::TOO_SOON && live::GetRegistrationRetrySeconds() == 42);
    Check("every outcome has words of its own", [] {
        std::set<std::string> words;
        for (int outcome = XODK_LIVE_REGISTRATION_OUTCOME_UNKNOWN; outcome <= XODK_LIVE_REGISTRATION_OUTCOME_TOO_SOON; outcome++)
            words.insert(xodk_live_describe_registration_outcome(static_cast<xodk_live_registration_outcome>(outcome)));
        return words.size() == 5 && !words.contains("unknown");
    }());
    // The other two requests have no outcome, whatever their replies say.
    exchangeReply = makeReply(ok, "{\"success\":true,\"result\":\"key-sent\"}");
    CheckResult("a console registration whose reply names a result starts", live::StartConsoleRegistration(registration), live::Result::SUCCESS);
    static_cast<void>(SettleRegistration(&rig));
    Check("it has no outcome", live::GetRegistrationRequestResult() == live::Result::SUCCESS &&
                                   live::GetRegistrationRequestOutcome() == RegistrationOutcome::UNKNOWN);
    exchangeReply = makeReply(tooMany, "{\"success\":false,\"error\":\"wait\",\"retry_after\":42}");
    CheckResult("a request for a recovery key that is told to wait starts", live::StartRecoveryKeyRequest(recovery), live::Result::SUCCESS);
    static_cast<void>(SettleRegistration(&rig));
    Check("it is throttled without an outcome or seconds",
          live::GetRegistrationRequestResult() == live::Result::THROTTLED && live::GetRegistrationRequestOutcome() == RegistrationOutcome::UNKNOWN &&
              live::GetRegistrationRetrySeconds() == 0);
    // A request that got no reply has none either, and a cancelled one forgets the outcome before it.
    exchangeReply = makeReply(ok, "{\"success\":true,\"result\":\"key-sent\"}");
    exchangeResult = live::Result::TIMED_OUT;
    CheckResult("a request whose exchange times out starts", live::StartRegistrationRequest(request), live::Result::SUCCESS);
    static_cast<void>(SettleRegistration(&rig));
    Check("it has no outcome", live::GetRegistrationRequestResult() == live::Result::TIMED_OUT &&
                                   live::GetRegistrationRequestOutcome() == RegistrationOutcome::UNKNOWN);
    exchangeResult = live::Result::SUCCESS;
    CheckResult("a request whose key is sent starts", live::StartRegistrationRequest(request), live::Result::SUCCESS);
    static_cast<void>(SettleRegistration(&rig));
    Check("its outcome is read", live::GetRegistrationRequestOutcome() == RegistrationOutcome::KEY_SENT);
    isExchangeHeld = true;
    CheckResult("the next request starts", live::StartRegistrationRequest(request), live::Result::SUCCESS);
    live::CancelRegistrationRequest();
    isExchangeHeld = false;
    Check("cancelled, it has no outcome", live::GetRegistrationRequestResult() == live::Result::CANCELLED &&
                                              live::GetRegistrationRequestOutcome() == RegistrationOutcome::UNKNOWN);
    exchangeReply = "HTTP/1.1 200 OK\r\n";
    static_cast<void>(TakeEvents());

    // One request at a time, whichever of the three.
    isExchangeHeld = true;
    CheckResult("a request starts whose host takes its time", live::StartRegistrationRequest(request), live::Result::SUCCESS);
    CheckResult("a console registration meanwhile", live::StartConsoleRegistration(registration), live::Result::BUSY);
    CheckResult("a request for a recovery key meanwhile", live::StartRecoveryKeyRequest(recovery), live::Result::BUSY);
    CheckResult("a second request for a registration meanwhile", live::StartRegistrationRequest(request), live::Result::BUSY);
    rig.Run(Milliseconds(500));
    Check("it is under way, and a sign-in runs beside it",
          live::GetRegistrationRequestResult() == live::Result::RUNNING && rig.SignInFirst() == SignInState::SIGNED_IN);
    live::SignOut();
    isExchangeHeld = false;
    static_cast<void>(SettleRegistration(&rig));
    CheckResult("and ends when its host has answered", live::GetRegistrationRequestResult(), live::Result::SUCCESS);
    static_cast<void>(TakeEvents());

    xodk_live_registration_service cancelService = {"register.example.org", 8080, "/console", REGISTRATION_PUBLIC_KEY,
                                                    sizeof(REGISTRATION_PUBLIC_KEY)};
    // A cancelled request ends at once, without an event; its thread is told and ends, and the next request starts.
    isExchangeHeld = true;
    int cancelledBefore = cancelledExchangeCount;
    size_t sentBeforeCancel = exchangeRequests.size();
    CheckResult("a request starts that will be cancelled", live::StartConsoleRegistration(registration), live::Result::SUCCESS);
    rig.Run(Milliseconds(300));
    live::CancelRegistrationRequest();
    CheckResult("a cancelled request says so at once", live::GetRegistrationRequestResult(), live::Result::CANCELLED);
    Check("with no status", live::GetRegistrationRequestStatus(), 0);
    CheckResult("the next request starts at once", live::StartRecoveryKeyRequest(recovery), live::Result::SUCCESS);
    for (int wait = 0; wait < 2000 && cancelledExchangeCount == cancelledBefore; wait++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    Check("the cancelled request's thread was told and ended its exchange", cancelledExchangeCount, cancelledBefore + 1);
    isExchangeHeld = false;
    events = SettleRegistration(&rig);
    Check("the request after it ends with its own event alone",
          events == registrationEvent + live::DescribeResult(live::Result::SUCCESS) && exchangeRequests.size() == sentBeforeCancel + 1);
    live::CancelRegistrationRequest();
    CheckResult("a cancel with nothing under way changes nothing", live::GetRegistrationRequestResult(), live::Result::SUCCESS);
    isExchangeHeld = true;
    Check("the C API cancels too", xodk_live_start_registration_request(&cancelService, "person@example.com") == XODK_LIVE_SUCCESS);
    xodk_live_cancel_registration_request();
    Check("and says so", xodk_live_get_registration_request_result() == XODK_LIVE_CANCELLED && TakeEvents().empty());
    isExchangeHeld = false;

    // What is refused at the call.
    size_t sent = exchangeRequests.size();
    live::ConsoleRegistration bad = registration;
    bad.service.host = {};
    CheckResult("no host", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad.service.host = "two words";
    CheckResult("a host with a blank", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad = registration;
    bad.service.path = "console";
    CheckResult("a path without its slash", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad.service.path = "/a\r\nX: y";
    CheckResult("a path with a line end", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad = registration;
    bad.service.port = 0;
    CheckResult("port 0", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad = registration;
    bad.service.publicKey = {};
    CheckResult("no public key", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad.service.publicKey = std::as_bytes(std::span(SHORT_PUBLIC_KEY));
    CheckResult("a public key of 1024 bits", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad.service.publicKey = std::as_bytes(std::span(REGISTRATION_PRIVATE_KEY)).first(100);
    CheckResult("a public key that is none", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad = registration;
    const std::string longText(live::MAX_REGISTRATION_TEXT_BYTES + 1, 'k');
    bad.registrationKey = longText;
    CheckResult("a registration key that is too long", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    bad = registration;
    bad.gamertag = "1234567890123456";
    CheckResult("a gamertag of 16 bytes", live::StartConsoleRegistration(bad), live::Result::INVALID_ARGUMENT);
    live::RegistrationRequest badRequest = request;
    badRequest.email = {};
    CheckResult("a request for a registration without an address", live::StartRegistrationRequest(badRequest), live::Result::INVALID_ARGUMENT);
    badRequest.email = longText;
    CheckResult("an address that is too long", live::StartRegistrationRequest(badRequest), live::Result::INVALID_ARGUMENT);
    live::RecoveryKeyRequest badRecovery = recovery;
    badRecovery.gamertag = {};
    CheckResult("a request for a recovery key without a gamertag", live::StartRecoveryKeyRequest(badRecovery), live::Result::INVALID_ARGUMENT);
    // A console that signs in with nothing of its own has nothing to register, and says why; the two requests need
    // no console.
    keys::ConsoleIdentity ownIdentity = rig.world.console.identity;
    struct CredentialsCase {
        const char *name;
        void (*change)(keys::ConsoleIdentity *identity);
        live::ConsoleCredentials credentials;
        uint32_t kernelStatus;
        uint8_t characters;
        bool hasNonDigits;
    };
    const CredentialsCase credentialsCases[] = {
        {"a console with credentials of its own", [](keys::ConsoleIdentity *) {}, live::ConsoleCredentials::OK, 0, 12, false},
        {"a development kit", [](keys::ConsoleIdentity *identity) { identity->developmentKit = true; }, live::ConsoleCredentials::DEVELOPMENT_KIT, 0,
         12, false},
        {"an EEPROM that cannot be read",
         [](keys::ConsoleIdentity *identity) {
             identity->hasSerialNumber = false;
             identity->serialNumberStatus = 0xC0000001;
             identity->hasOnlineKey = false;
             identity->onlineKeyStatus = 0xC0000001;
         },
         live::ConsoleCredentials::EEPROM_UNREADABLE, 0xC0000001, 0, false},
        {"a serial number that cannot be read",
         [](keys::ConsoleIdentity *identity) {
             identity->hasSerialNumber = false;
             identity->serialNumberStatus = 0xC0000034;
         },
         live::ConsoleCredentials::SERIAL_NUMBER_UNREADABLE, 0xC0000034, 0, false},
        {"a serial number with a letter", [](keys::ConsoleIdentity *identity) { identity->serialNumber[5] = 'A'; },
         live::ConsoleCredentials::SERIAL_NUMBER_NOT_DIGITS, 0, 12, true},
        {"a serial number of nine digits", [](keys::ConsoleIdentity *identity) { identity->serialNumber[9] = '\0'; },
         live::ConsoleCredentials::SERIAL_NUMBER_NOT_DIGITS, 0, 9, false},
        {"an online key that cannot be read",
         [](keys::ConsoleIdentity *identity) {
             identity->hasOnlineKey = false;
             identity->onlineKeyStatus = 0xC000000D;
         },
         live::ConsoleCredentials::ONLINE_KEY_UNREADABLE, 0xC000000D, 12, false},
        {"a hard-disk key of zeros", [](keys::ConsoleIdentity *identity) { identity->hardDiskKey.fill(std::byte{0}); },
         live::ConsoleCredentials::OK, 0, 12, false},
    };
    std::vector<std::string> credentialsNames;
    bool distinctCredentials = true;
    for (int value = 0; value <= static_cast<int>(live::ConsoleCredentials::ONLINE_KEY_UNREADABLE); value++) {
        std::string name = live::DescribeConsoleCredentials(static_cast<live::ConsoleCredentials>(value));
        distinctCredentials = distinctCredentials && !name.empty() && name != "unknown" && !Contains(credentialsNames, name);
        credentialsNames.push_back(name);
    }
    Check("every case of the console's credentials has a description of its own", distinctCredentials && credentialsNames.size() == 6);
    for (const CredentialsCase &credentialsCase : credentialsCases) {
        rig.world.console.identity = ownIdentity;
        credentialsCase.change(&rig.world.console.identity);
        live::ConsoleCredentialsStatus status = live::GetConsoleCredentialsStatus();
        Check(std::string(credentialsCase.name) + ": the status says so",
              status.credentials == credentialsCase.credentials && status.kernelStatus == credentialsCase.kernelStatus &&
                  status.serialNumberCharacters == credentialsCase.characters && status.serialNumberHasNonDigits == credentialsCase.hasNonDigits);
        bool zeroKey = std::string(credentialsCase.name) == "a hard-disk key of zeros";
        Check(std::string(credentialsCase.name) + ": the status says whether the hard-disk key is zeros", status.hardDiskKeyIsZero == zeroKey);
        xodk_live_console_credentials_status fromC;
        xodk_live_get_console_credentials_status(&fromC);
        Check(std::string(credentialsCase.name) + ": the C API says the same",
              fromC.credentials == static_cast<uint8_t>(credentialsCase.credentials) && fromC.kernel_status == credentialsCase.kernelStatus &&
                  fromC.serial_number_characters == credentialsCase.characters && fromC.hard_disk_key_is_zero == zeroKey);
        std::string described = live::DescribeConsoleCredentials(credentialsCase.credentials);
        if (credentialsCase.credentials == live::ConsoleCredentials::OK)
            continue;
        logLines.clear();
        CheckResult(std::string(credentialsCase.name) + ": its registration is refused at the call", live::StartConsoleRegistration(registration),
                    live::Result::NO_CONSOLE_CREDENTIALS);
        Check(std::string(credentialsCase.name) + ": the log says which case it is", std::ranges::any_of(logLines, [&described](const std::string &line) {
            return line.find(described) != std::string::npos;
        }));
    }
    // A console with a hard-disk key of zeros, as an unlocked disk has, registers what it holds: the key as it is, 32
    // zeros, and its online key as stored.
    rig.world.console.identity = ownIdentity;
    rig.world.console.identity.hardDiskKey = keys::ConsoleKey{};
    logLines.clear();
    CheckResult("a console with a hard-disk key of zeros starts its registration", live::StartConsoleRegistration(registration), live::Result::SUCCESS);
    events = SettleRegistration(&rig);
    Check("the service takes it", events, registrationEvent + live::DescribeResult(live::Result::SUCCESS));
    Check("it opens to the serial number, a hard-disk key of 32 zeros and the online key as stored", OpenSealedRequest(LastExchangeRequest()),
          "{\"serial_number\":\"123456789012\",\"hdd_key\":\"00000000000000000000000000000000\",\"online_key\":\"" + wrappedKey +
              "\",\"mac_address\":\"00:50:f2:" + address + "\"}");
    Check("the log says that the key is zeros, and no more of it", std::ranges::any_of(logLines, [](const std::string &line) {
        return line.find("hard-disk key is all zeros") != std::string::npos;
    }));
    rig.world.console.identity = ownIdentity;
    rig.world.console.identity.developmentKit = true;
    CheckResult("a development kit", live::StartConsoleRegistration(registration), live::Result::NO_CONSOLE_CREDENTIALS);
    rig.world.console.identity = ownIdentity;
    rig.world.console.identity.hasSerialNumber = false;
    CheckResult("a console without a serial number", live::StartConsoleRegistration(registration), live::Result::NO_CONSOLE_CREDENTIALS);
    rig.world.console.identity = ownIdentity;
    rig.world.console.identity.serialNumber[5] = 'A';
    CheckResult("a serial number that is not twelve digits", live::StartConsoleRegistration(registration), live::Result::NO_CONSOLE_CREDENTIALS);
    rig.world.console.identity = ownIdentity;
    rig.world.console.identity.hasOnlineKey = false;
    CheckResult("a console without an online key", live::StartConsoleRegistration(registration), live::Result::NO_CONSOLE_CREDENTIALS);
    Check("a request for a registration needs no console of its own",
          live::StartRegistrationRequest(request) == live::Result::SUCCESS && !SettleRegistration(&rig).empty() &&
              live::GetRegistrationRequestResult() == live::Result::SUCCESS);
    rig.world.console.identity = ownIdentity;
    sent = exchangeRequests.size();
    networkStarts = false;
    CheckResult("without a network", live::StartConsoleRegistration(registration), live::Result::NO_NETWORK);
    networkStarts = true;
    randomBytesFail = true;
    CheckResult("without random bytes", live::StartConsoleRegistration(registration), live::Result::FAILED);
    randomBytesFail = false;
    Check("none of them sent anything, left an event or a running request",
          exchangeRequests.size() == sent && TakeEvents().empty() && live::GetRegistrationRequestResult() == live::Result::SUCCESS);

    // The C API.
    xodk_live_registration_service fromC = {"register.example.org", 8080, "/console", REGISTRATION_PUBLIC_KEY, sizeof(REGISTRATION_PUBLIC_KEY)};
    Check("the C API registers the console with a key",
          xodk_live_start_console_registration(&fromC, "C-KEY", nullptr, nullptr) == XODK_LIVE_SUCCESS &&
              xodk_live_get_registration_request_result() == XODK_LIVE_RUNNING);
    static_cast<void>(SettleRegistration(&rig));
    Check("and the service reads the same", xodk_live_get_registration_request_result() == XODK_LIVE_SUCCESS &&
                                                xodk_live_get_registration_request_status() == 200 &&
                                                OpenSealedRequest(LastExchangeRequest()) == console + ",\"registration_key\":\"C-KEY\"}");
    Check("the C API's two requests start and end",
          xodk_live_start_registration_request(&fromC, "person@example.com") == XODK_LIVE_SUCCESS && !SettleRegistration(&rig).empty() &&
              OpenSealedRequest(LastExchangeRequest()) == "{\"email\":\"person@example.com\"}" &&
              xodk_live_start_recovery_key_request(&fromC, "Player One") == XODK_LIVE_SUCCESS && !SettleRegistration(&rig).empty() &&
              OpenSealedRequest(LastExchangeRequest()) == "{\"gamertag\":\"Player One\"}");

    // The log names the requests and their ends, and nothing a request carried.
    bool clean = true;
    bool named = false;
    for (const std::string &line : logLines) {
        for (const char *secret : {"0102030405060708", "707172737475", "123456789012", "ABCD-EFGH", "RECOVER-99", "C-KEY", "example.com", "00:50:f2"})
            clean = clean && line.find(secret) == std::string::npos;
        clean = clean && line.find(wrappedKey.substr(0, 12)) == std::string::npos;
        named = named || line.find("the console registration ended: \"success\", status 200") != std::string::npos;
    }
    Check("the log names each request's end", named);
    Check("and no key, address or value of the console", clean);

    // Live shuts down under a request: it is waited for and ends without an event.
    isExchangeHeld = true;
    CheckResult("a request starts before the shutdown", live::StartRecoveryKeyRequest(recovery), live::Result::SUCCESS);
    std::thread release([]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        isExchangeHeld = false;
    });
    live::Shutdown();
    release.join();
    Check("the shutdown ends it as cancelled, without an event",
          live::GetRegistrationRequestResult() == live::Result::CANCELLED && TakeEvents().empty());
}

// The C API of the profile requests says what the C++ API says (c_checks.c).
void TestCProfiles()
{
    Rig rig;
    size_t before = static_cast<size_t>(checks);
    RunCProfileChecks(NoteCCheck, RunCFrame);
    Check("the C checks of the profile requests ran", static_cast<size_t>(checks) - before >= 12);
}

}  // namespace

// --- The live area's services, on the rig

namespace xodk::live {

online::keys::ConsoleAccess &GetConsoleAccess()
{
    slowConsole.console = &activeRig->world.console;
    return slowConsole;
}

online::ticket_cache::CacheStorage &GetCacheStorage()
{
    slowStorage.storage = &activeRig->world.tickets;
    return slowStorage;
}

Result OpenServices(online::logon::Interfaces *interfaces)
{
    if (!networkStarts)
        return Result::NO_NETWORK;
    if (!areServicesOpen)
        openCount++;
    areServicesOpen = true;
    *interfaces = activeRig->world.GetInterfaces();
    interfaces->transport = &activeRig->wire;
    interfaces->console = &GetConsoleAccess();
    interfaces->ticketCache = &GetCacheStorage();
    return Result::SUCCESS;
}

void CloseServices()
{
    areServicesOpen = false;
    closeCount++;
}

void LockServices()
{
    if (lockDepth == 0) {
        servicesMutex.lock();
        lockTaken = std::chrono::steady_clock::now();
    }
    lockDepth++;
    lockCount++;
}

void UnlockServices()
{
    lockDepth--;
    if (lockDepth > 0)
        return;
    auto held = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - lockTaken);
    longestLockHold = std::max(longestLockHold, held);
    servicesMutex.unlock();
}

// The suite has no network thread: nothing waits for the lock.
LockTimes GetLockTimes()
{
    return {longestLockHold, std::chrono::microseconds{0}};
}

NetworkThreadStack GetNetworkThreadStack()
{
    return {0, 0};
}

void ResetLockTimes()
{
    longestLockHold = std::chrono::microseconds{0};
}

Result StartSessionStack(online::logon::Logon *, online::sessions::Peers *peers, online::sessions::Quality *)
{
    if (!stackStarts)
        return Result::FAILED;
    activeRig->sockets = std::make_unique<online::sessions::SocketInterface>(peers, &activeRig->stack);
    stackStartCount++;
    return Result::SUCCESS;
}

void StopSessionStack()
{
    if (activeRig->sockets != nullptr)
        stackStopCount++;
    activeRig->sockets.reset();
}

online::logon::Milliseconds GetFrameTime()
{
    return activeRig->world.now;
}

uint64_t GetSystemTime()
{
    return activeRig->world.environment.systemTime;
}

uint16_t GetConsoleLanguage()
{
    return 3;
}

Result StartNetwork(std::array<std::byte, online::keys::ETHERNET_ADDRESS_BYTES> *ethernetAddress)
{
    if (!networkStarts)
        return Result::NO_NETWORK;
    *ethernetAddress = activeRig->world.network.GetEthernetAddress();
    return Result::SUCCESS;
}

bool FillRandomBytes(std::span<std::byte> bytes)
{
    if (randomBytesFail)
        return false;
    static std::mt19937 generator(987654321);
    for (std::byte &each : bytes)
        each = static_cast<std::byte>(generator() & 0xFF);
    return true;
}

// Called on a request's thread.
Result ExchangeWithHost(const char *host, uint16_t port, std::span<const std::byte> request, std::chrono::milliseconds,
                        const std::atomic<bool> &cancelled, std::span<std::byte> reply, size_t *replyBytes)
{
    while (isExchangeHeld && !cancelled)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (cancelled) {
        cancelledExchangeCount++;
        return Result::CANCELLED;
    }
    std::lock_guard lock(exchangeMutex);
    exchangeHosts.push_back(std::string(host) + ":" + std::to_string(port));
    exchangeRequests.emplace_back(reinterpret_cast<const char *>(request.data()), request.size());
    *replyBytes = std::min(reply.size(), exchangeReply.size());
    std::memcpy(reply.data(), exchangeReply.data(), *replyBytes);
    return exchangeResult;
}

void WriteLogLine(const char *line)
{
    logLines.push_back(line);
}

}  // namespace xodk::live

int main()
{
    TestPlayers();
    TestServiceTitle();
    TestDescriptions();
    TestFailedSignIns();
    TestLostConnection();
    TestSignIn();
    TestServiceStatus();
    TestUserResults();
    TestNATDecision();
    TestStoredUserOrder();
    TestStoredUserRemoval();
    TestProfileCalls();
    TestProfileRequest();
    TestStoredProfile();
    TestPasscode();
    TestGuests();
    TestEvents();
    TestLog();
    TestSignInLimit();
    TestSessionCalls();
    TestHostedSession();
    TestHostedSessions();
    TestSessionFailures();
    TestSearch();
    TestSessionKeys();
    TestJoin();
    TestUpstreamLimit();
    TestHostJoined();
    TestQuality();
    TestAdvertisedAgain();
    TestSlowDisk();
    TestSteadyUpdate();
    TestSteadySessions();
    TestLostBetweenSteps();
    TestFriendCalls();
    TestFriendsList();
    TestFriendChanges();
    TestGamertagRequest();
    TestFullFriendsList();
    TestInvitations();
    TestInvitationUnwatched();
    TestAcceptedInvitation();
    TestMutedUsers();
    TestListsOnDisk();
    TestSteadyFriends();
    TestMessages();
    TestMessageFailures();
    TestMessagesRefused();
    TestStatistics();
    TestLeaderboard();
    TestCApi();
    TestCSessions();
    TestCFriends();
    TestCMessages();
    TestCProfiles();
    TestRegistration();
    std::printf("%s: done, %d passed, %d failed\n", SUITE_NAME, checks - failures, failures);
    return failures;
}
