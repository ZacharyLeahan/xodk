// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title's side of the profile requests (<xodk/live/profiles.hpp>), on the sign-in's objects of live.cpp: a
// sign-in without users that asks for the accounts service alone, one request to that service
// (online/accounts/accounts.h) once the sign-in is established, whose first segment starts the service's own
// association with its gateway (online/logon/logon.h), sent once and given 180 seconds, and for a creation
// or a recovery the stored account the reply becomes (online/keys/keys.h). The request's body is built when the
// request starts, so that no text of the caller's is kept, and gets the console's id once the sign-in knows it. The
// hard disk is read and written without the lock, after the step that took the reply. An account's key lives in the
// request's memory from the reply to the store and is wiped there; neither it nor a pass code's inputs are logged.

#include <xodk/live/profiles.hpp>

#include <algorithm>
#include <cstring>
#include <new>
#include <type_traits>
#include "live/sign_in.h"
#include "online/byte_fields.h"

namespace xodk::live {

namespace accounts = online::accounts;
namespace keys = online::keys;
namespace logon = online::logon;
namespace services = online::services;
namespace ticket_cache = online::ticket_cache;

static_assert(std::is_same_v<GamertagName, accounts::ReservedName>);

namespace {

// --- The request under way

// From the start of the request to the end of its reply.
constexpr logon::Milliseconds REQUEST_TIMEOUT{180000};

enum class Kind : uint8_t {
    CREATION,
    RECOVERY,
    GAMERTAG_CHECK,
    CONSOLE_ACCOUNT,  // no request to the accounts service: the sign-in of the console's machine account alone
};

enum class Step : uint8_t {
    IDLE,
    SIGNING_IN,  // the sign-in of the console alone is under way
    REQUESTING,  // the request is with the service
    STORING,     // the reply came: the hard disk is written after the step, without the lock
};

// The room for a reply's body: the account of a creation or a recovery, or a gamertag check's names.
constexpr size_t REPLY_BYTES = 2 + 20 * MAX_GAMERTAG_NAMES;
static_assert(REPLY_BYTES >= accounts::ACCOUNT_REPLY_BYTES);

// What a request needs while it runs. Made by the first request and kept until Shutdown.
struct ProfileRequest {
    Kind kind = Kind::CREATION;
    Step step = Step::IDLE;
    bool wasLinked = false;  // the request's segments had an established association to travel on
    services::Call call;
    std::array<std::byte, accounts::MAXIMUM_CREATION_REQUEST_BYTES> body{};
    size_t bodyBytes = 0;
    std::array<std::byte, REPLY_BYTES> replyBody{};

    // What the stored record takes from the caller, and what it takes from the reply.
    std::array<char, GAMERTAG_BYTES> gamertag{};
    std::optional<uint32_t> passcode;
    accounts::AccountReply reply;
    keys::CipherVector vector{};
};

// The request's memory; null before the first request and after Shutdown.
ProfileRequest *request = nullptr;

// How the last request ended, and what it left for the title.
Result requestResult = Result::SUCCESS;
Result consoleAccountResult = Result::SUCCESS;
uint32_t requestServiceCode = 0;
bool hasNewProfile = false;
StoredUser newProfile{};
std::array<accounts::ReservedName, MAX_GAMERTAG_NAMES> gamertagNames{};
size_t gamertagNameCount = 0;

const char *DescribeKind(Kind kind)
{
    switch (kind) {
    case Kind::CREATION:
        return "profile creation";
    case Kind::RECOVERY:
        return "profile recovery";
    case Kind::GAMERTAG_CHECK:
        return "gamertag check";
    case Kind::CONSOLE_ACCOUNT:
        return "console account request";
    }
    return "unknown";
}

const char *GetPath(Kind kind)
{
    switch (kind) {
    case Kind::CREATION:
        return accounts::CREATION_PATH;
    case Kind::RECOVERY:
        return accounts::RECOVERY_PATH;
    case Kind::GAMERTAG_CHECK:
        return accounts::RESERVATION_PATH;
    case Kind::CONSOLE_ACCOUNT:
        break;
    }
    return "";
}

// Wipes what the request held of an account: the reply with its key, the body with the person's details, and the pass
// code.
void WipeRequest()
{
    request->body.fill(std::byte{0});
    request->replyBody.fill(std::byte{0});
    request->reply = accounts::AccountReply{};
    request->passcode.reset();
    request->vector.fill(std::byte{0});
}

// Ends the request with its result and tells the title.
void FinishRequest(Result result)
{
    Log(LogLevel::STATES, "the %s ended: \"%s\", service code 0x%08X", DescribeKind(request->kind), DescribeResult(result),
        static_cast<unsigned>(requestServiceCode));
    WipeRequest();
    request->step = Step::IDLE;
    bool consoleAccount = request->kind == Kind::CONSOLE_ACCOUNT;
    (consoleAccount ? consoleAccountResult : requestResult) = result;
    Event event{};
    event.kind = consoleAccount ? EventKind::CONSOLE_ACCOUNT_REQUEST_DONE : EventKind::PROFILE_REQUEST_DONE;
    event.result = result;
    PushEvent(event);
}

// Takes the request off the service and ends the sign-in it ran on. Called with the lock.
void LeaveService()
{
    SignIn *signIn = GetSignIn();
    signIn->transport.Release(&request->call);
    signIn->logon.SignOut();
}

// --- Starting a request

// True for a gamertag a stored account takes: 1 to 15 bytes.
bool IsStorableGamertag(std::string_view gamertag)
{
    return !gamertag.empty() && gamertag.size() < GAMERTAG_BYTES;
}

// A pass code as an account stores it, the first input in the lowest byte; false for an input that is none.
bool PackPasscode(const std::optional<std::array<PasscodeInput, PASSCODE_INPUTS>> &inputs, std::optional<uint32_t> *packed)
{
    packed->reset();
    if (!inputs.has_value())
        return true;
    uint32_t value = 0;
    for (size_t index = 0; index < inputs->size(); index++) {
        uint8_t input = static_cast<uint8_t>((*inputs)[index]);
        bool known = (input >= static_cast<uint8_t>(PasscodeInput::DPAD_UP) && input <= static_cast<uint8_t>(PasscodeInput::Y)) ||
                     input == static_cast<uint8_t>(PasscodeInput::LEFT_TRIGGER) || input == static_cast<uint8_t>(PasscodeInput::RIGHT_TRIGGER);
        if (!known)
            return false;
        value |= static_cast<uint32_t>(input) << (8 * index);
    }
    *packed = value;
    return true;
}

// SUCCESS when a request may start: no sign-in is under way or stands, and no request runs.
Result CheckIdle()
{
    SignInState state = GetSignInState();
    if (state == SignInState::SIGNING_IN || state == SignInState::SIGNED_IN || IsProfileRequestRunning())
        return Result::BUSY;
    return Result::SUCCESS;
}

// SUCCESS when the hard disk has a slot for a profile it does not hold yet; NO_FREE_SLOT; FAILED for a disk that cannot
// be read.
Result CheckFreeSlot()
{
    keys::ConsoleAccess &console = GetConsoleAccess();
    uint32_t slot = 0;
    switch (keys::FindUserStoreSlot(console, console.ReadTitleIdentity().environmentTag.data(), console.ReadIdentity().hardDiskKey, std::nullopt,
                                    &slot)) {
    case keys::Result::SUCCESS:
        return Result::SUCCESS;
    case keys::Result::NO_FREE_SLOT:
        return Result::NO_FREE_SLOT;
    default:
        break;
    }
    return Result::FAILED;
}

// True when the hard disk holds a whole record of a user with this gamertag: the two compared byte by byte, with the
// ASCII letters' case ignored and every other byte as it is.
bool HoldsGamertag(std::string_view gamertag)
{
    keys::ConsoleAccess &console = GetConsoleAccess();
    std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> accounts{};
    size_t count = keys::LoadUserAccounts(console, console.ReadTitleIdentity().environmentTag.data(), console.ReadIdentity().hardDiskKey, accounts);
    auto toLower = [](char character) {
        return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
    };
    for (size_t index = 0; index < count; index++) {
        std::string_view stored(accounts[index].gamertag.data(), online::GetTextLength(accounts[index].gamertag));
        bool same = std::ranges::equal(stored, gamertag, [&toLower](char first, char second) {
            return toLower(first) == toLower(second);
        });
        if (same)
            return true;
    }
    return false;
}

// The request's memory, made when there is none; null when there is no memory for it.
ProfileRequest *GetRequestMemory()
{
    if (request == nullptr)
        request = new (std::nothrow) ProfileRequest;
    return request;
}

Result ResultOfBuild(accounts::BuildResult built)
{
    switch (built) {
    case accounts::BuildResult::SUCCESS:
        return Result::SUCCESS;
    case accounts::BuildResult::STRING_TOO_LONG:
        return Result::INVALID_ARGUMENT;
    case accounts::BuildResult::BUFFER_TOO_SMALL:
        return Result::TOO_LARGE;
    }
    return Result::FAILED;
}

// Starts the sign-in of the console alone that the request built in the request's memory runs on. SUCCESS: under way.
Result BeginRequest(Kind kind)
{
    // A sign-in that failed is left first, as StartSignIn leaves it.
    SignOut();
    Result opened = OpenSignIn();
    if (opened != Result::SUCCESS) {
        WipeRequest();
        return opened;
    }
    SignIn *signIn = GetSignIn();
    logon::Request signInRequest;
    const std::array<uint32_t, 1> serviceIds = {logon::SERVICE_ACCOUNTS};
    signInRequest.serviceIds = serviceIds;
    signInRequest.title = GetServiceTitle();
    // The console's account alone is proved by the machine's own exchange, asked for anew: a kept ticket proves
    // nothing about the service the console's DNS servers lead to now.
    if (kind == Kind::CONSOLE_ACCOUNT) {
        signInRequest.machineAccountOnly = true;
        signInRequest.useTicketCache = false;
    }
    ServiceLock lock;
    logon::Result started = signIn->logon.Start(signInRequest, GetFrameTime());
    if (started != logon::Result::RUNNING) {
        Result refused = ResultOfSignIn(started, signIn->logon.GetServiceCode());
        signIn->logon.SignOut();
        WipeRequest();
        return refused;
    }
    request->kind = kind;
    request->step = Step::SIGNING_IN;
    (kind == Kind::CONSOLE_ACCOUNT ? consoleAccountResult : requestResult) = Result::RUNNING;
    requestServiceCode = 0;
    hasNewProfile = false;
    newProfile = StoredUser{};
    gamertagNames = {};
    gamertagNameCount = 0;
    Log(LogLevel::STATES, "the %s started", DescribeKind(kind));
    return Result::SUCCESS;
}

// --- The request's course

// The sign-in is established: the body gets the console's id, which every request starts with, and goes out.
void SendRequest(logon::Milliseconds now)
{
    SignIn *signIn = GetSignIn();
    online::WriteLittleEndian<uint64_t>(request->body, 0, signIn->logon.GetMachineId());
    services::CallResult started =
        signIn->transport.StartCall(&request->call, logon::SERVICE_ACCOUNTS, GetPath(request->kind), std::span(request->body).first(request->bodyBytes),
                                    request->replyBody, now, REQUEST_TIMEOUT);
    if (started != services::CallResult::RUNNING) {
        Log(LogLevel::STATES, "the request to the accounts service did not start: \"%s\"", services::DescribeCallResult(started));
        LeaveService();
        FinishRequest(ResultOfCall(started));
        return;
    }
    request->wasLinked = false;
    request->step = Step::REQUESTING;
}

// The service answered with a failure code of its own: the request ends with it as it is.
void FinishRefused(uint32_t code)
{
    requestServiceCode = code;
    FinishRequest(Result::SERVICE_FAILED);
}

// The reply was not understood: a code that cannot be read, a failure status without a code, a record that is cut
// short or is no account. code is what stands in the service's code's place, for a log.
void FinishNotUnderstood(uint32_t code)
{
    requestServiceCode = code;
    FinishRequest(Result::INVALID_REPLY);
}

// A reply came. A failure code the service spelled out ends the request with that code; a reply that names none in
// a way that can be read and is no answer either was not understood. A creation's and a recovery's record becomes an
// account to store after the step; a gamertag check's names end the request.
void TakeReply()
{
    SignIn *signIn = GetSignIn();
    const services::ReplyHead &head = request->call.GetReplyHead();
    bool hasReadableCode = head.hasServiceCode && !head.isServiceCodeUnreadable;
    uint32_t code = request->call.GetCode(logon::CODE_FAILED);
    if (head.isServiceCodeDecimal)
        Log(LogLevel::STATES, "the accounts service wrote its code in decimal: read as 0x%08X", static_cast<unsigned>(head.serviceCode));
    std::span<const std::byte> body = request->call.GetReplyBody();
    accounts::ReplyResult read = accounts::ReplyResult::SUCCESS;
    size_t nameCount = 0;
    if (request->kind == Kind::GAMERTAG_CHECK) {
        read = accounts::ReadReservationReply(code, body, gamertagNames, &nameCount);
    } else {
        read = accounts::ReadAccountReply(code, body, &request->reply);
        // An account for a request that named no gamertag is no profile: without a name it could not sign in.
        if (read == accounts::ReplyResult::SUCCESS && request->gamertag[0] == '\0') {
            request->reply = accounts::AccountReply{};
            read = accounts::ReplyResult::MALFORMED;
        }
        if (read == accounts::ReplyResult::SUCCESS)
            signIn->environment->FillRandom(request->vector);
    }
    LeaveService();
    if (read == accounts::ReplyResult::SERVICE_FAILED && hasReadableCode) {
        FinishRefused(code);
        return;
    }
    if (read != accounts::ReplyResult::SUCCESS) {
        Log(LogLevel::STATES, "the accounts service's reply was not understood: \"%s\", status %u", accounts::DescribeReplyResult(read),
            static_cast<unsigned>(head.status));
        FinishNotUnderstood(read == accounts::ReplyResult::SERVICE_FAILED ? code : services::CODE_REPLY_NOT_UNDERSTOOD);
        return;
    }
    if (request->kind == Kind::GAMERTAG_CHECK) {
        gamertagNameCount = std::min(nameCount, gamertagNames.size());
        requestServiceCode = code;
        FinishRequest(Result::SUCCESS);
        return;
    }
    request->step = Step::STORING;
}

}  // namespace

// --- The profile requests' part of the sign-in (live/sign_in.h)

bool IsProfileRequestRunning()
{
    return request != nullptr && request->step != Step::IDLE;
}

void StepProfiles(logon::Result established, logon::Milliseconds now)
{
    if (request == nullptr)
        return;
    SignIn *signIn = GetSignIn();
    switch (request->step) {
    case Step::IDLE:
    case Step::STORING:
        break;
    case Step::SIGNING_IN:
        if (established == logon::Result::RUNNING)
            break;
        // The console's account is all that was asked for: the service took it.
        if (request->kind == Kind::CONSOLE_ACCOUNT && established == logon::Result::MACHINE_ACCOUNT_PROVEN) {
            LeaveService();
            FinishRequest(Result::SUCCESS);
            break;
        }
        if (established != logon::Result::ESTABLISHED) {
            Result failed = ResultOfSignIn(established, signIn->logon.GetServiceCode());
            Log(LogLevel::STATES, "the sign-in of the console ended: \"%s\", service code 0x%08X, ticket server error %d",
                logon::DescribeResult(established), static_cast<unsigned>(signIn->logon.GetServiceCode()),
                static_cast<int>(signIn->logon.GetServerErrorCode()));
            LogIgnoredErrors();
            if (established == logon::Result::CLOCK_SKEW)
                LogClockFailure();
            LeaveService();
            FinishRequest(failed);
            break;
        }
        SendRequest(now);
        break;
    case Step::REQUESTING: {
        logon::ServiceLink reached = signIn->logon.GetServiceLink(logon::SERVICE_ACCOUNTS);
        if (reached == logon::ServiceLink::ESTABLISHED || reached == logon::ServiceLink::SIGN_IN)
            request->wasLinked = true;
        services::CallResult ended = request->call.GetResult();
        if (ended == services::CallResult::RUNNING)
            break;
        if (ended == services::CallResult::COMPLETE) {
            TakeReply();
            break;
        }
        Log(LogLevel::STATES, "the request to the accounts service got no reply: \"%s\"", services::DescribeCallResult(ended));
        LeaveService();
        // A gateway that never answered the key exchange is a service that cannot be reached, not a connection lost.
        if (ended == services::CallResult::LINK_DOWN && !request->wasLinked)
            FinishRequest(Result::SERVICE_UNREACHABLE);
        else
            FinishRequest(ResultOfCall(ended));
        break;
    }
    }
}

void RunProfileDiskWork()
{
    if (request == nullptr || request->step != Step::STORING)
        return;
    std::string_view gamertag(request->gamertag.data(), online::GetTextLength(request->gamertag));
    StoredUser stored{};
    Result result = StoreProfile(request->reply, gamertag, request->passcode, request->vector, request->kind == Kind::RECOVERY, &stored);
    if (result == Result::SUCCESS) {
        hasNewProfile = true;
        newProfile = stored;
    }
    FinishRequest(result);
}

void ForgetProfiles()
{
    CancelProfileRequest();
    delete request;
    request = nullptr;
}

Result StoreProfile(const accounts::AccountReply &reply, std::string_view gamertag, std::optional<uint32_t> passcode, const keys::CipherVector &vector,
                    bool isRecovery, StoredUser *stored)
{
    *stored = StoredUser{};
    keys::ConsoleAccess &console = GetConsoleAccess();
    keys::ConsoleIdentity identity = console.ReadIdentity();
    Result result = Result::INVALID_ARGUMENT;
    std::optional<keys::AccountRecord> account = accounts::MakeAccountRecord(reply, gamertag, passcode, accounts::ComputeStamp(GetSystemTime()));
    if (account.has_value()) {
        keys::Result written =
            keys::StoreUserAccount(console, console.ReadTitleIdentity().environmentTag.data(), identity.hardDiskKey, *account, vector, nullptr);
        if (written == keys::Result::SUCCESS) {
            stored->id = account->userId;
            stored->gamertag = account->gamertag;
            stored->requiresPasscode = (account->userOptions & keys::OPTION_PASSCODE_REQUIRED) != 0;
            result = Result::SUCCESS;
        } else {
            Log(LogLevel::STATES, "the profile was not stored: \"%s\"", keys::DescribeResult(written));
            result = Result::STORAGE_FAILED;
        }
        account->key.fill(std::byte{0});
    }
    // The tickets kept for the account were made with the key it had before.
    if (isRecovery) {
        ticket_cache::ClearResult cleared = ticket_cache::ClearTickets(GetCacheStorage(), identity.hardDiskKey);
        if (cleared != ticket_cache::ClearResult::SUCCESS)
            Log(LogLevel::STATES, "the kept sign-in tickets were not cleared: \"%s\"", ticket_cache::DescribeClearResult(cleared));
    }
    return result;
}

// --- Creating a profile

Result StartCreateProfile(const NewProfile &profile)
{
    Result idle = CheckIdle();
    if (idle != Result::SUCCESS)
        return idle;
    // A request without a gamertag is sent as it is: it can make no profile, and asks the console for no slot.
    bool isNamed = !profile.gamertag.empty();
    std::optional<uint32_t> passcode;
    if ((isNamed && !IsStorableGamertag(profile.gamertag)) || !PackPasscode(profile.passcode, &passcode))
        return Result::INVALID_ARGUMENT;
    accounts::CreationRequest message;
    message.birthDate = profile.birthDate;
    message.operatorOffers = profile.operatorOffers;
    message.partnerOffers = profile.partnerOffers;
    message.countryId = profile.countryId;
    message.languageId = GetConsoleLanguage();
    message.cardTypeId = profile.cardTypeId;
    message.cardExpiry = profile.cardExpiry;
    message.gamertag = profile.gamertag;
    message.firstName = profile.firstName;
    message.lastName = profile.lastName;
    message.street1 = profile.street1;
    message.street2 = profile.street2;
    message.district = profile.district;
    message.city = profile.city;
    message.state = profile.state;
    message.postalCode = profile.postalCode;
    message.telephonePrefix = profile.telephonePrefix;
    message.telephoneNumber = profile.telephoneNumber;
    message.telephoneExtension = profile.telephoneExtension;
    message.cardHolder = profile.cardHolder;
    message.cardNumber = profile.cardNumber;
    message.email = profile.email;
    message.bankCode = profile.bankCode;
    message.branchCode = profile.branchCode;
    message.checkDigits = profile.checkDigits;
    message.voucher = profile.voucher;
    if (GetRequestMemory() == nullptr)
        return Result::OUT_OF_MEMORY;
    Result built = ResultOfBuild(accounts::BuildCreationRequest(message, request->body, &request->bodyBytes));
    if (built != Result::SUCCESS)
        return built;
    Result slotCheck = isNamed ? CheckFreeSlot() : Result::SUCCESS;
    if (slotCheck != Result::SUCCESS) {
        WipeRequest();
        return slotCheck;
    }
    request->gamertag = {};
    if (isNamed)
        std::memcpy(request->gamertag.data(), profile.gamertag.data(), profile.gamertag.size());
    request->passcode = passcode;
    return BeginRequest(Kind::CREATION);
}

// --- Recovering a profile

Result StartRecoverProfile(const ProfileRecovery &recovery)
{
    Result idle = CheckIdle();
    if (idle != Result::SUCCESS)
        return idle;
    std::optional<uint32_t> passcode;
    if (!IsStorableGamertag(recovery.gamertag) || !PackPasscode(recovery.passcode, &passcode))
        return Result::INVALID_ARGUMENT;
    accounts::RecoveryRequest message;
    message.gamertag = recovery.gamertag;
    message.telephonePrefix = recovery.telephonePrefix;
    message.telephoneNumber = recovery.telephoneNumber;
    message.telephoneExtension = recovery.telephoneExtension;
    message.postalCode = recovery.postalCode;
    message.cardHolder = recovery.cardHolder;
    message.cardNumber = recovery.cardNumber;
    if (GetRequestMemory() == nullptr)
        return Result::OUT_OF_MEMORY;
    Result built = ResultOfBuild(accounts::BuildRecoveryRequest(message, request->body, &request->bodyBytes));
    if (built != Result::SUCCESS)
        return built;
    // A full console still takes the recovery of a profile it holds, which is replaced in its slot. Whether the
    // service's account is that profile's user shows only in the reply: when it is another's, nothing is stored.
    Result slotCheck = CheckFreeSlot();
    if (slotCheck == Result::NO_FREE_SLOT && HoldsGamertag(recovery.gamertag))
        slotCheck = Result::SUCCESS;
    if (slotCheck != Result::SUCCESS) {
        WipeRequest();
        return slotCheck;
    }
    request->gamertag = {};
    std::memcpy(request->gamertag.data(), recovery.gamertag.data(), recovery.gamertag.size());
    request->passcode = passcode;
    return BeginRequest(Kind::RECOVERY);
}

// --- Asking about a gamertag

Result StartCheckGamertag(std::string_view gamertag, uint8_t countryId)
{
    Result idle = CheckIdle();
    if (idle != Result::SUCCESS)
        return idle;
    if (!IsStorableGamertag(gamertag))
        return Result::INVALID_ARGUMENT;
    accounts::ReservationRequest message;
    message.countryId = countryId;
    message.maximumNames = MAX_GAMERTAG_NAMES;
    message.gamertag = gamertag;
    if (GetRequestMemory() == nullptr)
        return Result::OUT_OF_MEMORY;
    Result built = ResultOfBuild(accounts::BuildReservationRequest(message, request->body, &request->bodyBytes));
    if (built != Result::SUCCESS)
        return built;
    return BeginRequest(Kind::GAMERTAG_CHECK);
}

// --- A request's end

Result GetProfileRequestResult()
{
    return requestResult;
}

uint32_t GetProfileServiceCode()
{
    return requestServiceCode;
}

bool GetNewProfile(StoredUser *user)
{
    *user = hasNewProfile ? newProfile : StoredUser{};
    return hasNewProfile;
}

size_t GetGamertagNames(std::span<GamertagName> names)
{
    size_t count = std::min(gamertagNameCount, names.size());
    for (size_t index = 0; index < count; index++)
        names[index] = gamertagNames[index];
    return gamertagNameCount;
}

void CancelProfileRequest()
{
    if (!IsProfileRequestRunning())
        return;
    {
        ServiceLock lock;
        LeaveService();
    }
    Log(LogLevel::STATES, "the %s was cancelled", DescribeKind(request->kind));
    WipeRequest();
    request->step = Step::IDLE;
    (request->kind == Kind::CONSOLE_ACCOUNT ? consoleAccountResult : requestResult) = Result::CANCELLED;
}

// --- The console's account alone

Result StartConsoleAccountRequest()
{
    Result idle = CheckIdle();
    if (idle != Result::SUCCESS)
        return idle;
    if (GetRequestMemory() == nullptr)
        return Result::OUT_OF_MEMORY;
    return BeginRequest(Kind::CONSOLE_ACCOUNT);
}

Result GetConsoleAccountRequestResult()
{
    return consoleAccountResult;
}

void CancelConsoleAccountRequest()
{
    if (IsProfileRequestRunning() && request->kind == Kind::CONSOLE_ACCOUNT)
        CancelProfileRequest();
}

}  // namespace xodk::live
