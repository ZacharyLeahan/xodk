// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The registration's call on the console (console_registration_call.hpp).

#include "console_registration_call.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <malloc.h>
#include <new>
#include <span>
#include <thread>
#include <vector>
#include <xodk/console/kernel.h>
#include <xodk/debug/output.hpp>
#include <xodk/network/tls.hpp>
#include <xodk/title/title.hpp>

namespace dash::console_registration {

namespace tls = xodk::network::tls;

struct Call {
    std::thread worker;
    std::atomic<bool> done{false};
    const Endpoint *endpoint = nullptr;
    bool refusedHere = false;  // the service does not take this console's values: nothing was sent, and no thread runs
    Outcome refusal = Outcome::REGISTERED;
    std::string machineName;  // "SN." and the serial number
    std::string request;  // holds the console's keys until it was sent
    // Written by the worker before it sets done.
    bool authoritiesRead = false;  // the certificate list was read from the dash's XBE
    tls::Result result = tls::Result::FAILED;
    std::string reply;
};

namespace {

// The most of a reply that is read.
constexpr size_t MOST_REPLY_BYTES = 64 * 1024;
// The section of the dash's XBE that holds the certificate authorities (the Makefile's XODK_XBE_FILES), and the most
// it may hold: Mozilla's list is 200 KB.
constexpr const char *AUTHORITIES_SECTION = "ca_bundle";
constexpr size_t MOST_AUTHORITIES_BYTES = 1024 * 1024;

// The calls that were cancelled and whose threads have not ended yet.
std::vector<Call *> cancelledCalls;

// Overwrites a text that held a key, so that the bytes do not stay in freed memory.
void WipeText(std::string *text)
{
    volatile char *bytes = text->data();
    for (size_t index = 0; index < text->size(); index++)
        bytes[index] = 0;
    text->clear();
}

// The console's four values. False when the kernel does not give the serial number, the network address or the
// online key.
bool ReadConsoleValues(ConsoleValues *console)
{
    ULONG type = 0;
    ULONG length = 0;
    bool read = NT_SUCCESS(ExQueryNonVolatileSetting(XC_FACTORY_SERIAL_NUMBER, &type, console->serialNumber.data(), console->serialNumber.size(), &length)) &&
                NT_SUCCESS(
                    ExQueryNonVolatileSetting(XC_FACTORY_ETHERNET_ADDR, &type, console->networkAddress.data(), console->networkAddress.size(), &length)) &&
                NT_SUCCESS(
                    ExQueryNonVolatileSetting(XC_FACTORY_ONLINE_KEY, &type, console->storedOnlineKey.data(), console->storedOnlineKey.size(), &length));
    static_assert(sizeof(XboxHDKey) == sizeof(console->hardDiskKey));
    std::memcpy(console->hardDiskKey.data(), XboxHDKey, console->hardDiskKey.size());
    return read;
}

// The certificate authorities from the dash's own XBE on disk, as the file is now: the list's text is read, parsed and
// freed here, so that it is in memory for the time of this call alone; the parsed certificates live as long as
// authorities does. False when the section cannot be read (the XBE was replaced by one without it, or is being
// written): the debug output says how.
bool ReadAuthorities(tls::CertificateAuthorities &authorities, tls::Result *result)
{
    std::vector<uint8_t> list;
    xodk::title::SectionResult read = xodk::title::ReadOwnSection(AUTHORITIES_SECTION, MOST_AUTHORITIES_BYTES, &list);
    if (read != xodk::title::SectionResult::SUCCESS) {
        xodk::debug::output::Print("dash: certificate list: %s\n", xodk::title::DescribeSectionResult(read));
        return false;
    }
    *result = tls::AddCertificateAuthorities(authorities, std::as_bytes(std::span<const uint8_t>(list)));
    return true;
}

// The authorities, the connection with the certificate verified, the request, the reply to its end.
void AskService(Call *call)
{
    tls::CertificateAuthorities authorities;
    tls::Result result = tls::Result::FAILED;
    call->authoritiesRead = ReadAuthorities(authorities, &result);
    tls::Connection connection;
    if (result == tls::Result::SUCCESS) {
        tls::ClientSettings settings;
        settings.authorities = &authorities;
        settings.verification = tls::Verification::VERIFY;
        settings.timeout = std::chrono::milliseconds(CALL_WAIT_MILLISECONDS);
        result = tls::Connect(connection, call->endpoint->host, call->endpoint->port, settings);
    }
    // Only a connection whose certificate verified gets the request.
    if (result == tls::Result::SUCCESS)
        result = tls::Send(connection, call->request);
    WipeText(&call->request);
    std::array<std::byte, 2048> buffer;
    while (result == tls::Result::SUCCESS && call->reply.size() < MOST_REPLY_BYTES) {
        size_t received = 0;
        result = tls::Receive(connection, buffer, &received);
        if (result == tls::Result::SUCCESS)
            call->reply.append(reinterpret_cast<const char *>(buffer.data()), received);
    }
    // The server closing the connection ends a reply that was asked for with "Connection: close".
    if (result == tls::Result::CLOSED && !call->reply.empty())
        result = tls::Result::SUCCESS;
    tls::Close(connection);
    call->result = result;
}

// The worker. The parsed certificates took 640 KB, all freed by now: the heap gives them back to the system.
void RunCall(Call *call)
{
    AskService(call);
    malloc_trim(0);
    call->done.store(true);
}

// How a call that got no reply failed, as an outcome.
Outcome OutcomeOfFailure(tls::Result result)
{
    switch (result) {
    case tls::Result::CERTIFICATE_UNTRUSTED:
    case tls::Result::CERTIFICATE_NAME_MISMATCH:
    case tls::Result::CERTIFICATE_EXPIRED:
    case tls::Result::CERTIFICATE_PIN_MISMATCH:
    case tls::Result::NO_AUTHORITIES:
    case tls::Result::FILE_UNREADABLE:
    case tls::Result::BAD_CERTIFICATE_DATA:
        return Outcome::CERTIFICATE_NOT_ACCEPTED;
    default:
        break;
    }
    return Outcome::NOT_REACHABLE;
}

}  // namespace

Call *StartCall(const Endpoint &endpoint, const std::vector<std::string> &gamertags, std::string_view dashVersion)
{
    ConsoleValues console;
    bool read = ReadConsoleValues(&console);
    Call *call = read ? new (std::nothrow) Call : nullptr;
    if (call != nullptr) {
        call->endpoint = &endpoint;
        call->machineName = "SN." + std::string(console.serialNumber.data(), console.serialNumber.size());
        call->refusal = CheckConsole(endpoint, console);
        call->refusedHere = call->refusal != Outcome::REGISTERED;
        if (call->refusedHere) {
            call->done.store(true);
        } else {
            std::string body = BuildBody(endpoint, console, gamertags);
            call->request = BuildRequest(endpoint, dashVersion, body);
            WipeText(&body);
            call->worker = std::thread(RunCall, call);
        }
    }
    console = ConsoleValues{};
    return call;
}

bool IsCallDone(const Call *call)
{
    return call->done.load();
}

Reply TakeReply(Call *call)
{
    if (call->worker.joinable())
        call->worker.join();
    Reply reply;
    if (call->refusedHere)
        reply.outcome = call->refusal;
    else if (!call->authoritiesRead)
        reply.outcome = Outcome::CERTIFICATES_NOT_READABLE;
    else if (call->result == tls::Result::SUCCESS)
        reply = ParseReply(*call->endpoint, call->reply);
    else
        reply.outcome = OutcomeOfFailure(call->result);
    reply.machineName = call->machineName;
    WipeText(&call->reply);
    delete call;
    return reply;
}

void CancelCall(Call *call)
{
    cancelledCalls.push_back(call);
}

void FreeEndedCalls()
{
    for (size_t index = cancelledCalls.size(); index > 0; index--) {
        Call *call = cancelledCalls[index - 1];
        if (!call->done.load())
            continue;
        if (call->worker.joinable())
            call->worker.join();
        WipeText(&call->reply);
        delete call;
        cancelledCalls.erase(cancelledCalls.begin() + static_cast<std::ptrdiff_t>(index - 1));
    }
}

}  // namespace dash::console_registration
