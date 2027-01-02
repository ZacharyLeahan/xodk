// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title's side of a service's sealed registration interface (<xodk/live/registration.hpp>): each of the three
// requests is a plaintext (online/registration/registration.h; a console's values are read as a sign-in reads them,
// online/keys/keys.h) sealed into the request's body with random bytes of the SDK's generator, and sent by a thread of
// its own, since the exchange with the host waits for
// the network (live/services.h); Update takes the thread's outcome and tells the title. Every buffer that held a key
// or a typed text in the clear is wiped before the call that filled it returns, and no log line names one.

#include <xodk/live/registration.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <xodk/crypto/cipher.hpp>
#include <xodk/runtime/files/json.hpp>
#include "live/sign_in.h"
#include "online/registration/registration.h"
#include "online/services/services.h"

namespace xodk::live {

namespace cipher = crypto::cipher;
namespace json = runtime::files::json;
namespace keys = online::keys;
namespace registration = online::registration;
namespace services = online::services;

namespace {

// --- The registration under way

// From the connection's start to the reply's status.
constexpr std::chrono::milliseconds EXCHANGE_LIMIT{20000};

// What a reply needs room for: its status line, its headers and a body of a line of JSON.
constexpr size_t REPLY_BYTES = 2048;

// The most of a reply's body that is kept after the request for GetRegistrationRequestOutcome: the bodies read are
// under a hundred bytes, and a longer one says nothing this SDK knows.
constexpr size_t KEPT_BODY_BYTES = 256;

// What a request is called in the log.
enum class Kind : uint8_t {
    REGISTRATION_REQUEST,
    RECOVERY_KEY_REQUEST,
    CONSOLE_REGISTRATION,
};

const char *DescribeKind(Kind kind)
{
    switch (kind) {
    case Kind::REGISTRATION_REQUEST:
        return "request for a registration";
    case Kind::RECOVERY_KEY_REQUEST:
        return "request for a recovery key";
    case Kind::CONSOLE_REGISTRATION:
        return "console registration";
    }
    return "unknown";
}

// What a request needs while it runs. Made by a start call and freed when the request has ended.
struct Registration {
    std::array<char, registration::MAXIMUM_HOST_BYTES + 1> host{};
    uint16_t port = 0;
    Kind kind = Kind::CONSOLE_REGISTRATION;
    std::array<char, registration::MAXIMUM_HEAD_BYTES + registration::MAXIMUM_BODY_BYTES> request{};
    size_t requestBytes = 0;
    std::array<std::byte, REPLY_BYTES> reply{};
    size_t replyBytes = 0;
    Result exchanged = Result::FAILED;  // how the exchange with the host ended, set by the thread
    std::atomic<bool> isCancelled{false};  // tells the thread to end its exchange
    std::atomic<bool> isDone{false};
    std::thread worker;
};

// The registration that runs; null when none does.
Registration *running = nullptr;

// The requests that were cancelled and whose threads have not ended yet: each is freed once its thread has.
std::vector<Registration *> cancelledRequests;

// How the last one ended.
Result registrationResult = Result::SUCCESS;
uint32_t registrationStatus = 0;

// The body of the last reply to a request for a registration, and what it says once it was read (ReadKeptBody).
std::array<char, KEPT_BODY_BYTES> keptBody{};
size_t keptBodyBytes = 0;
bool isKeptBodyRead = true;
RegistrationOutcome registrationOutcome = RegistrationOutcome::UNKNOWN;
uint32_t registrationRetrySeconds = 0;

// Forgets the last reply's body and what it said.
void ForgetOutcome()
{
    keptBodyBytes = 0;
    isKeptBodyRead = true;
    registrationOutcome = RegistrationOutcome::UNKNOWN;
    registrationRetrySeconds = 0;
}

// Keeps the body of a whole reply for the outcome: nothing of a reply whose headers have not ended, or whose body is
// longer than what is kept.
void KeepBody(std::span<const std::byte> reply)
{
    services::ReplyHead head;
    if (services::ParseReplyHead(reply, &head) != services::HeadState::COMPLETE)
        return;
    std::span<const std::byte> body = reply.subspan(head.headBytes);
    if (body.empty() || body.size() > keptBody.size())
        return;
    std::memcpy(keptBody.data(), body.data(), body.size());
    keptBodyBytes = body.size();
    isKeptBodyRead = false;
}

// The seconds of a reply's "retry_after": a whole or a real number, cut to 0..MAX_REGISTRATION_RETRY_SECONDS; 0 for
// anything else.
uint32_t ReadRetrySeconds(const json::Value &value)
{
    double seconds = 0;
    if (value.GetType() == json::ValueType::INTEGER)
        seconds = static_cast<double>(value.GetIntegerValue(0));
    else if (value.GetType() == json::ValueType::REAL)
        seconds = value.GetRealValue(0);
    // A number that is none (NaN) compares false and stays 0.
    if (!(seconds > 0))
        return 0;
    return seconds >= MAX_REGISTRATION_RETRY_SECONDS ? MAX_REGISTRATION_RETRY_SECONDS : static_cast<uint32_t>(seconds);
}

// Reads the kept body once: the JSON object in it (a chunked body has its sizes around it), its "result" for a
// success and its "error" and "retry_after" for a throttled request. Anything that cannot be read, a member that is
// missing and a word that is not known leave the outcome UNKNOWN.
void ReadKeptBody()
{
    if (isKeptBodyRead)
        return;
    isKeptBodyRead = true;
    std::string_view body(keptBody.data(), keptBodyBytes);
    size_t first = body.find('{');
    size_t last = body.rfind('}');
    if (first == std::string_view::npos || last == std::string_view::npos || last < first)
        return;
    json::Document document;
    if (json::Document::ParseText(body.substr(first, last - first + 1), json::ParseOptions{}, &document, nullptr) != json::Result::SUCCESS)
        return;
    json::Value root = document.GetRoot();
    if (registrationResult == Result::SUCCESS) {
        std::string result = root.GetMember("result").GetStringValue("");
        if (result == "key-sent")
            registrationOutcome = RegistrationOutcome::KEY_SENT;
        else if (result == "key-resent")
            registrationOutcome = RegistrationOutcome::KEY_SENT_AGAIN;
        else if (result == "requested")
            registrationOutcome = RegistrationOutcome::WAITING_FOR_APPROVAL;
    } else if (registrationResult == Result::THROTTLED && root.GetMember("error").GetStringValue("") == "wait") {
        registrationOutcome = RegistrationOutcome::TOO_SOON;
        registrationRetrySeconds = ReadRetrySeconds(root.GetMember("retry_after"));
    }
}

// Overwrites memory that held a key, in a way the compiler does not drop.
void Wipe(void *memory, size_t size)
{
    volatile unsigned char *bytes = static_cast<volatile unsigned char *>(memory);
    for (size_t index = 0; index < size; index++)
        bytes[index] = 0;
}

// What the console's identity says about its credentials: the cases in the order a sign-in looks at them.
ConsoleCredentialsStatus ClassifyCredentials(const keys::ConsoleIdentity &identity)
{
    ConsoleCredentialsStatus status{};
    status.credentials = ConsoleCredentials::OK;
    size_t characters = static_cast<size_t>(std::find(identity.serialNumber.begin(), identity.serialNumber.end(), '\0') - identity.serialNumber.begin());
    bool allDigits = std::all_of(identity.serialNumber.begin(), identity.serialNumber.begin() + static_cast<std::ptrdiff_t>(characters),
                                 [](char character) {
                                     return character >= '0' && character <= '9';
                                 });
    bool hasHardDiskKey = std::ranges::any_of(identity.hardDiskKey, [](std::byte item) {
        return item != std::byte{0};
    });
    if (identity.developmentKit) {
        status.credentials = ConsoleCredentials::DEVELOPMENT_KIT;
    } else if (!identity.hasSerialNumber && !identity.hasOnlineKey) {
        status.credentials = ConsoleCredentials::EEPROM_UNREADABLE;
        status.kernelStatus = identity.serialNumberStatus;
    } else if (!identity.hasSerialNumber) {
        status.credentials = ConsoleCredentials::SERIAL_NUMBER_UNREADABLE;
        status.kernelStatus = identity.serialNumberStatus;
    } else if (characters != identity.serialNumber.size() || !allDigits) {
        status.credentials = ConsoleCredentials::SERIAL_NUMBER_NOT_DIGITS;
    } else if (!identity.hasOnlineKey) {
        status.credentials = ConsoleCredentials::ONLINE_KEY_UNREADABLE;
        status.kernelStatus = identity.onlineKeyStatus;
    }
    // A hard-disk key of zeros is a fact to show, not an obstacle: the sign-in unwraps the online key under it all the
    // same (online/keys/keys.h), and the service is sent it as it is.
    status.hardDiskKeyIsZero = !hasHardDiskKey;
    if (identity.hasSerialNumber) {
        status.serialNumberCharacters = static_cast<uint8_t>(characters);
        status.serialNumberHasNonDigits = !allDigits;
    }
    return status;
}

// The console's values as its EEPROM holds them once decrypted, for a service that derives the console's sign-in key
// itself: the serial number, the hard-disk key (which may be all zeros) and the online key still wrapped, with the
// Ethernet address. False, with facts zeroed, for a console that signs in with nothing of its own (ClassifyCredentials
// says why): it asks for its account under a name made from its Ethernet address and a key every such console has,
// which is nothing to register.
bool ReadConsoleFacts(const std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> &ethernetAddress, registration::ConsoleFacts *facts)
{
    *facts = registration::ConsoleFacts{};
    keys::ConsoleIdentity identity = GetConsoleAccess().ReadIdentity();
    ConsoleCredentialsStatus status = ClassifyCredentials(identity);
    bool isOwn = status.credentials == ConsoleCredentials::OK;
    if (isOwn) {
        facts->serialNumber = identity.serialNumber;
        facts->hardDiskKey = identity.hardDiskKey;
        std::memcpy(facts->onlineKey.data(), identity.storedOnlineKey.data(), facts->onlineKey.size());
        facts->ethernetAddress = ethernetAddress;
        if (status.hardDiskKeyIsZero)
            Log(LogLevel::STATES, "the console's hard-disk key is all zeros: it is registered as it is");
    } else {
        Log(LogLevel::STATES, "the console has no credentials to register: %s (kernel status 0x%08X, a serial number of %u characters%s)",
            DescribeConsoleCredentials(status.credentials), static_cast<unsigned>(status.kernelStatus),
            static_cast<unsigned>(status.serialNumberCharacters), status.serialNumberHasNonDigits ? " with one that is no digit" : "");
    }
    Wipe(&identity, sizeof(identity));
    return isOwn;
}



// True for a service a request can go to.
bool IsService(const RegistrationService &service)
{
    return registration::IsRequestTarget(service.host, service.path) && service.port != 0 && registration::IsServiceKey(service.publicKey);
}

// Seals plaintext for the service and starts the request's thread. plaintext is wiped. SUCCESS: under way.
Result SendSealed(Kind kind, const RegistrationService &service, std::span<char> plaintext, size_t plaintextBytes)
{
    std::array<std::byte, cipher::AES_256_KEY_BYTES> messageKey{};
    std::array<std::byte, cipher::GCM_NONCE_BYTES> nonce{};
    std::array<char, registration::MAXIMUM_BODY_BYTES> body{};
    size_t bodyBytes = 0;
    Result result = Result::FAILED;
    if (FillRandomBytes(messageKey) && FillRandomBytes(nonce)) {
        registration::SealResult sealed = registration::SealBody(service.publicKey, std::as_bytes(plaintext.first(plaintextBytes)), messageKey,
                                                                 nonce, body, &bodyBytes);
        if (sealed == registration::SealResult::SUCCESS)
            result = Result::SUCCESS;
        else if (sealed == registration::SealResult::INVALID_KEY)
            result = Result::INVALID_ARGUMENT;
        if (sealed != registration::SealResult::SUCCESS)
            Log(LogLevel::STATES, "the %s was not sealed: \"%s\"", DescribeKind(kind), registration::DescribeSealResult(sealed));
    }
    Wipe(plaintext.data(), plaintext.size());
    Wipe(messageKey.data(), messageKey.size());
    if (result != Result::SUCCESS)
        return result;
    Registration *made = new (std::nothrow) Registration;
    if (made == nullptr)
        return Result::OUT_OF_MEMORY;
    size_t headBytes = 0;
    if (!registration::BuildRequestHead(service.host, service.port, service.path, bodyBytes, made->request, &headBytes) ||
        headBytes + bodyBytes > made->request.size()) {
        delete made;
        return Result::INVALID_ARGUMENT;
    }
    std::memcpy(made->request.data() + headBytes, body.data(), bodyBytes);
    made->requestBytes = headBytes + bodyBytes;
    std::memcpy(made->host.data(), service.host.data(), service.host.size());
    made->port = service.port;
    made->kind = kind;
    running = made;
    registrationResult = Result::RUNNING;
    registrationStatus = 0;
    ForgetOutcome();
    Log(LogLevel::STATES, "the %s started", DescribeKind(kind));
    made->worker = std::thread([made]() {
        made->exchanged = ExchangeWithHost(made->host.data(), made->port, std::as_bytes(std::span(made->request).first(made->requestBytes)),
                                           EXCHANGE_LIMIT, made->isCancelled, made->reply, &made->replyBytes);
        made->isDone.store(true);
    });
    return Result::SUCCESS;
}

// What every start call checks first and does: one request at a time, a service that can be asked, the network up.
Result PrepareRequest(const RegistrationService &service, bool hasTexts, std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> *ethernetAddress)
{
    if (running != nullptr)
        return Result::BUSY;
    if (!hasTexts || !IsService(service))
        return Result::INVALID_ARGUMENT;
    return StartNetwork(ethernetAddress);
}

// The result of a reply's status.
Result ResultOfStatus(uint32_t status)
{
    switch (status) {
    case 200:
        return Result::SUCCESS;
    case 401:
        return Result::CONSOLE_KEYS_REFUSED;
    case 403:
        return Result::KEY_REFUSED;
    case 422:
        return Result::FIELD_REFUSED;
    case 429:
        return Result::THROTTLED;
    default:
        break;
    }
    return Result::SERVICE_FAILED;
}

// Ends the request that ran with its result and tells the title.
void FinishRegistration(Result result, uint32_t status)
{
    Kind kind = running->kind;
    running->worker.join();
    delete running;
    running = nullptr;
    registrationResult = result;
    registrationStatus = status;
    Log(LogLevel::STATES, "the %s ended: \"%s\", status %u", DescribeKind(kind), DescribeResult(result), static_cast<unsigned>(status));
    Event event{};
    event.kind = EventKind::REGISTRATION_REQUEST_DONE;
    event.result = result;
    PushEvent(event);
}

// Frees the cancelled requests whose threads have ended; with wait, waits for each of them to end first.
void FreeCancelledRequests(bool wait)
{
    for (size_t index = cancelledRequests.size(); index > 0; index--) {
        Registration *cancelled = cancelledRequests[index - 1];
        if (!wait && !cancelled->isDone.load())
            continue;
        cancelled->worker.join();
        delete cancelled;
        cancelledRequests.erase(cancelledRequests.begin() + static_cast<std::ptrdiff_t>(index - 1));
    }
}

}  // namespace

// --- The registration's part of a step (live/sign_in.h)

void StepRegistration()
{
    FreeCancelledRequests(false);
    if (running == nullptr || !running->isDone.load())
        return;
    if (running->exchanged != Result::SUCCESS) {
        FinishRegistration(running->exchanged, 0);
        return;
    }
    std::optional<uint32_t> status = registration::ParseStatus(std::span(running->reply).first(running->replyBytes));
    if (!status.has_value()) {
        FinishRegistration(Result::INVALID_REPLY, 0);
        return;
    }
    // What a request for a registration's reply says beside its status is read when the title asks.
    if (running->kind == Kind::REGISTRATION_REQUEST && (*status == 200 || *status == 429))
        KeepBody(std::span(running->reply).first(running->replyBytes));
    FinishRegistration(ResultOfStatus(*status), *status);
}

void ForgetRegistration()
{
    CancelRegistrationRequest();
    // A cancelled exchange ends at its next look at its flag, or with the look-up or the connection it is in.
    FreeCancelledRequests(true);
}

// --- The console's credentials

const char *DescribeConsoleCredentials(ConsoleCredentials credentials)
{
    switch (credentials) {
    case ConsoleCredentials::OK:
        return "the console has credentials of its own";
    case ConsoleCredentials::DEVELOPMENT_KIT:
        return "the kernel reports a development kit";
    case ConsoleCredentials::EEPROM_UNREADABLE:
        return "the EEPROM could not be read";
    case ConsoleCredentials::SERIAL_NUMBER_UNREADABLE:
        return "the serial number could not be read";
    case ConsoleCredentials::SERIAL_NUMBER_NOT_DIGITS:
        return "the serial number is not twelve digits";
    case ConsoleCredentials::ONLINE_KEY_UNREADABLE:
        return "the online key could not be read";
    }
    return "unknown";
}

ConsoleCredentialsStatus GetConsoleCredentialsStatus()
{
    keys::ConsoleIdentity identity = GetConsoleAccess().ReadIdentity();
    ConsoleCredentialsStatus status = ClassifyCredentials(identity);
    Wipe(&identity, sizeof(identity));
    return status;
}

// --- The requests

Result StartRegistrationRequest(const RegistrationRequest &request)
{
    std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> ethernetAddress{};
    bool hasTexts = !request.email.empty() && request.email.size() <= MAX_REGISTRATION_TEXT_BYTES;
    Result prepared = PrepareRequest(request.service, hasTexts, &ethernetAddress);
    if (prepared != Result::SUCCESS)
        return prepared;
    std::array<char, registration::MAXIMUM_PLAINTEXT_BYTES> plaintext{};
    size_t plaintextBytes = 0;
    if (!registration::BuildEmailPlaintext(request.email, plaintext, &plaintextBytes))
        return Result::INVALID_ARGUMENT;
    return SendSealed(Kind::REGISTRATION_REQUEST, request.service, plaintext, plaintextBytes);
}

Result StartRecoveryKeyRequest(const RecoveryKeyRequest &request)
{
    std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> ethernetAddress{};
    bool hasTexts = !request.gamertag.empty() && request.gamertag.size() < GAMERTAG_BYTES;
    Result prepared = PrepareRequest(request.service, hasTexts, &ethernetAddress);
    if (prepared != Result::SUCCESS)
        return prepared;
    std::array<char, registration::MAXIMUM_PLAINTEXT_BYTES> plaintext{};
    size_t plaintextBytes = 0;
    if (!registration::BuildGamertagPlaintext(request.gamertag, plaintext, &plaintextBytes))
        return Result::INVALID_ARGUMENT;
    return SendSealed(Kind::RECOVERY_KEY_REQUEST, request.service, plaintext, plaintextBytes);
}

Result StartConsoleRegistration(const ConsoleRegistration &target)
{
    std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> ethernetAddress{};
    bool hasTexts = target.registrationKey.size() <= MAX_REGISTRATION_TEXT_BYTES && target.gamertag.size() < GAMERTAG_BYTES &&
                    target.recoveryKey.size() <= MAX_REGISTRATION_TEXT_BYTES;
    Result prepared = PrepareRequest(target.service, hasTexts, &ethernetAddress);
    if (prepared != Result::SUCCESS)
        return prepared;
    registration::ConsoleFacts facts;
    if (!ReadConsoleFacts(ethernetAddress, &facts))
        return Result::NO_CONSOLE_CREDENTIALS;
    registration::ConsoleProof proof;
    proof.registrationKey = target.registrationKey;
    proof.gamertag = target.gamertag;
    proof.recoveryKey = target.recoveryKey;
    std::array<char, registration::MAXIMUM_PLAINTEXT_BYTES> plaintext{};
    size_t plaintextBytes = 0;
    bool built = registration::BuildConsolePlaintext(facts, proof, plaintext, &plaintextBytes);
    Wipe(&facts, sizeof(facts));
    if (!built) {
        Wipe(plaintext.data(), plaintext.size());
        return Result::FAILED;
    }
    return SendSealed(Kind::CONSOLE_REGISTRATION, target.service, plaintext, plaintextBytes);
}

void CancelRegistrationRequest()
{
    if (running == nullptr)
        return;
    Log(LogLevel::STATES, "the %s was cancelled", DescribeKind(running->kind));
    running->isCancelled.store(true);
    // The body is sealed, and still nothing of it stays longer than the thread needs it.
    cancelledRequests.push_back(running);
    running = nullptr;
    registrationResult = Result::CANCELLED;
    registrationStatus = 0;
    ForgetOutcome();
    FreeCancelledRequests(false);
}

Result GetRegistrationRequestResult()
{
    return registrationResult;
}

uint32_t GetRegistrationRequestStatus()
{
    return registrationStatus;
}

const char *DescribeRegistrationOutcome(RegistrationOutcome outcome)
{
    switch (outcome) {
    case RegistrationOutcome::UNKNOWN:
        return "the service did not say";
    case RegistrationOutcome::KEY_SENT:
        return "a registration key was sent";
    case RegistrationOutcome::KEY_SENT_AGAIN:
        return "a new registration key was sent and the earlier one revoked";
    case RegistrationOutcome::WAITING_FOR_APPROVAL:
        return "the request waits for approval";
    case RegistrationOutcome::TOO_SOON:
        return "a registration key was sent moments ago";
    }
    return "unknown";
}

RegistrationOutcome GetRegistrationRequestOutcome()
{
    ReadKeptBody();
    return registrationOutcome;
}

uint32_t GetRegistrationRetrySeconds()
{
    ReadKeptBody();
    return registrationRetrySeconds;
}

}  // namespace xodk::live
