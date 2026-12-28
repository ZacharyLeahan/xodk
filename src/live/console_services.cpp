// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What Live runs on, on the console (live/services.h): the kernel's stored records, the online area's datagrams, name
// look-ups, clock and ticket cache files (online/logon/logon.h, online/ticket_cache/ticket_cache.h), the network as
// the console's settings start it with the consoles' sessions on its thread (online/sessions/console_stack.h), and
// the debug output. The names of the service's servers are asked of the DNS
// servers the network runs with: the ones the console's network settings name, else DHCP's. Console builds only.

#include "live/services.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <new>
#include <optional>
#include <xodk/console/settings.hpp>
#include <xodk/debug/output.hpp>
#include <xodk/network/network.hpp>
#include <xodk/network/sockets.hpp>
#include <xodk/network/tls.hpp>
#include "network/stack_thread.h"
#include "online/services/services.h"
#include "online/sessions/console_stack.h"

namespace xodk::live {

namespace keys = online::keys;
namespace logon = online::logon;
namespace sessions = online::sessions;
namespace ticket_cache = online::ticket_cache;

namespace {

// What a sign-in runs on, beside the console's stored records and cache files.
struct ConsoleServices {
    logon::ConsoleTransport transport;
    logon::ConsoleResolver resolver;
    logon::ConsoleEnvironment environment;
};

// Made by the first OpenServices; null before it and after CloseServices.
ConsoleServices *consoleServices = nullptr;

// The sessions on the network stack, from StartSessionStack to StopSessionStack; null otherwise.
sessions::ConsoleStack *sessionStack = nullptr;

// The network's lock while the title's thread holds it for Live, and how many LockServices stand. Only the thread
// that calls Live touches the two.
std::optional<network::StackLock> servicesLock;
int servicesLockDepth = 0;
// When the lock was taken, and the longest it has been held since ResetLockTimes.
std::chrono::steady_clock::time_point servicesLockTaken;
std::chrono::microseconds longestServicesLockHold{0};

}  // namespace

keys::ConsoleAccess &GetConsoleAccess()
{
    return keys::GetConsoleAccess();
}

// The cache files are those of the running title's environment.
ticket_cache::CacheStorage &GetCacheStorage()
{
    static ticket_cache::ConsoleCacheStorage storage(keys::GetConsoleAccess().ReadTitleIdentity().environmentTag.data());
    return storage;
}

Result StartNetwork(std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> *ethernetAddress)
{
    if (!network::IsStarted() && network::Initialize(nullptr) != network::InitializeResult::SUCCESS)
        return Result::NO_NETWORK;
    network::InterfaceAddresses addresses = network::GetAddresses();
    std::memcpy(ethernetAddress->data(), addresses.macAddress.data(), ethernetAddress->size());
    return Result::SUCCESS;
}

bool FillRandomBytes(std::span<std::byte> bytes)
{
    return network::tls::GenerateRandom(bytes) == network::tls::Result::SUCCESS;
}

// The time left of an exchange that started at start; at least a millisecond, so that a wait never becomes endless.
static std::chrono::milliseconds GetTimeLeft(std::chrono::steady_clock::time_point start, std::chrono::milliseconds limit)
{
    auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    return std::max(limit - spent, std::chrono::milliseconds{1});
}

// How long one wait for the reply lasts before the exchange looks at its cancel flag again.
static constexpr std::chrono::milliseconds CANCEL_CHECK_PERIOD{200};

// How long the rest of a reply is waited for once its first line has come: what a host costs that neither says how
// long its reply is nor closes the connection.
static constexpr std::chrono::milliseconds REPLY_REST_LIMIT{3000};

// Whether a reply has come whole: its headers have ended, and its body is as long as its Content-Length says. A head
// that cannot be read ends the reading too. A reply without a Content-Length is whole when its host closes.
static bool IsReplyWhole(std::span<const std::byte> reply)
{
    online::services::ReplyHead head;
    online::services::HeadState state = online::services::ParseReplyHead(reply, &head);
    if (state == online::services::HeadState::INCOMPLETE)
        return false;
    return state == online::services::HeadState::MALFORMED || (head.hasContentLength && reply.size() - head.headBytes >= head.contentLength);
}

Result ExchangeWithHost(const char *host, uint16_t port, std::span<const std::byte> request, std::chrono::milliseconds limit,
                        const std::atomic<bool> &cancelled, std::span<std::byte> reply, size_t *replyBytes)
{
    *replyBytes = 0;
    if (!network::IsStarted())
        return Result::NO_NETWORK;
    auto start = std::chrono::steady_clock::now();
    network::Ipv4Address address{};
    std::optional<network::Ipv4Address> literal = network::ParseAddress(host);
    if (literal.has_value())
        address = *literal;
    else if (network::ResolveHost(host, &address) != network::Result::SUCCESS)
        return Result::SERVICE_UNREACHABLE;
    if (cancelled.load())
        return Result::CANCELLED;
    if (std::chrono::steady_clock::now() - start >= limit)
        return Result::TIMED_OUT;
    network::TcpConnection connection;
    network::Result connected = network::Connect(connection, network::Endpoint{address, port}, GetTimeLeft(start, limit));
    if (connected != network::Result::SUCCESS)
        return connected == network::Result::TIMED_OUT ? Result::TIMED_OUT : Result::SERVICE_UNREACHABLE;
    if (cancelled.load())
        return Result::CANCELLED;
    network::Result sent = network::Send(connection, request, nullptr, GetTimeLeft(start, limit));
    if (sent != network::Result::SUCCESS)
        return sent == network::Result::TIMED_OUT ? Result::TIMED_OUT : Result::CONNECTION_LOST;
    // The reply's first line is what the request's result needs; the rest says more to a caller that reads it, and
    // is not worth a failure. The connection is closed with the socket.
    bool hasFirstLine = false;
    auto firstLineTime = start;
    while (*replyBytes < reply.size()) {
        if (cancelled.load())
            return Result::CANCELLED;
        auto now = std::chrono::steady_clock::now();
        if (hasFirstLine && (now - start >= limit || now - firstLineTime >= REPLY_REST_LIMIT))
            break;
        if (now - start >= limit)
            return Result::TIMED_OUT;
        size_t received = 0;
        network::Result taken =
            network::Receive(connection, reply.subspan(*replyBytes), &received, std::min(GetTimeLeft(start, limit), CANCEL_CHECK_PERIOD));
        if (taken == network::Result::TIMED_OUT)
            continue;
        if (taken != network::Result::SUCCESS)
            break;
        std::span<std::byte> fresh = reply.subspan(*replyBytes, received);
        *replyBytes += received;
        if (!hasFirstLine && std::find(fresh.begin(), fresh.end(), std::byte{'\n'}) != fresh.end()) {
            hasFirstLine = true;
            firstLineTime = std::chrono::steady_clock::now();
        }
        if (hasFirstLine && IsReplyWhole(reply.first(*replyBytes)))
            break;
    }
    return *replyBytes > 0 ? Result::SUCCESS : Result::CONNECTION_LOST;
}

uint16_t GetConsoleLanguage()
{
    return static_cast<uint16_t>(console::settings::GetLanguage());
}

Result OpenServices(logon::Interfaces *interfaces)
{
    if (!network::IsStarted() && network::Initialize(nullptr) != network::InitializeResult::SUCCESS)
        return Result::NO_NETWORK;
    if (consoleServices == nullptr)
        consoleServices = new (std::nothrow) ConsoleServices;
    if (consoleServices == nullptr)
        return Result::OUT_OF_MEMORY;
    interfaces->transport = &consoleServices->transport;
    interfaces->resolver = &consoleServices->resolver;
    interfaces->environment = &consoleServices->environment;
    interfaces->console = &keys::GetConsoleAccess();
    interfaces->ticketCache = &GetCacheStorage();
    return Result::SUCCESS;
}

void CloseServices()
{
    delete consoleServices;
    consoleServices = nullptr;
}

void LockServices()
{
    if (servicesLockDepth == 0) {
        servicesLock.emplace();
        servicesLockTaken = std::chrono::steady_clock::now();
    }
    servicesLockDepth++;
}

void UnlockServices()
{
    servicesLockDepth--;
    if (servicesLockDepth > 0)
        return;
    auto held = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - servicesLockTaken);
    longestServicesLockHold = std::max(longestServicesLockHold, held);
    servicesLock.reset();
}

LockTimes GetLockTimes()
{
    return {longestServicesLockHold, network::GetLongestStackThreadWait()};
}

NetworkThreadStack GetNetworkThreadStack()
{
    network::StackThreadUse use = network::GetStackThreadUse();
    return {use.deepestBytes, use.stackBytes};
}

void ResetLockTimes()
{
    longestServicesLockHold = std::chrono::microseconds{0};
    network::ResetLongestStackThreadWait();
}

Result StartSessionStack(logon::Logon *logon, sessions::Peers *peers, sessions::Quality *quality)
{
    if (sessionStack != nullptr)
        return Result::SUCCESS;
    if (consoleServices == nullptr)
        return Result::FAILED;
    sessionStack = new (std::nothrow) sessions::ConsoleStack({logon, &consoleServices->transport, peers, quality});
    if (sessionStack == nullptr)
        return Result::OUT_OF_MEMORY;
    if (sessionStack->Start())
        return Result::SUCCESS;
    StopSessionStack();
    return Result::FAILED;
}

void StopSessionStack()
{
    delete sessionStack;
    sessionStack = nullptr;
}

logon::Milliseconds GetFrameTime()
{
    return sessions::ConsoleStack::GetTime();
}

uint64_t GetSystemTime()
{
    return logon::ConsoleEnvironment().GetSystemTime();
}

void WriteLogLine(const char *line)
{
    debug::output::Print("%s\n", line);
}

}  // namespace xodk::live
