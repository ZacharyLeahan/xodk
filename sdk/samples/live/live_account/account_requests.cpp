// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The requests to the service and what their ends mean (account_requests.hpp).

#include "account_requests.hpp"

#include <algorithm>
#include <cstdio>
#include <xodk/live/profiles.hpp>
#include <xodk/ui/ui.hpp>

namespace account {

namespace live = xodk::live;

namespace {

// Which of Live's three kinds of request one is: each has a start, a result and a cancel of its own.
enum class RequestKind : uint8_t {
    REGISTRATION,
    PROFILE,
    CONSOLE_ACCOUNT,
};

RequestKind GetKind(Request request)
{
    switch (request) {
    case Request::ASK_REGISTRATION_KEY:
    case Request::REGISTER_CONSOLE:
    case Request::ASK_RECOVERY_KEY:
    case Request::REGISTER_FOR_RECOVERY:
        return RequestKind::REGISTRATION;
    case Request::CHECK_CONSOLE_ACCOUNT:
        return RequestKind::CONSOLE_ACCOUNT;
    default:
        return RequestKind::PROFILE;
    }
}

// A key as the service takes it: without the separators the keyboard's pattern wrote.
std::string StripSeparators(std::string key)
{
    std::erase(key, '-');
    return key;
}

}  // namespace

// --- Starting, waiting, cancelling

live::Result StartRequest(Request request, const Entry &entry, const RegistrationSettings &settings)
{
    // Every text is copied by the call that takes it, so these may go when the function returns.
    std::string registrationKey = StripSeparators(entry.registrationKey);
    std::string recoveryKey = StripSeparators(entry.recoveryKey);
    switch (request) {
    case Request::ASK_REGISTRATION_KEY:
        return live::StartRegistrationRequest({MakeRegistrationService(settings, settings.registrationKeyPath), entry.email});
    case Request::REGISTER_CONSOLE: {
        live::ConsoleRegistration registration;
        registration.service = MakeRegistrationService(settings, settings.consolePath);
        registration.registrationKey = registrationKey;
        return live::StartConsoleRegistration(registration);
    }
    case Request::CHECK_CONSOLE_ACCOUNT:
        return live::StartConsoleAccountRequest();
    case Request::CHECK_GAMERTAG:
        return live::StartCheckGamertag(entry.gamertag);
    case Request::CREATE_GAMERTAG: {
        // A service that wants a key for an account takes it as the voucher.
        live::NewProfile profile;
        profile.gamertag = entry.gamertag;
        profile.voucher = registrationKey;
        return live::StartCreateProfile(profile);
    }
    case Request::ASK_RECOVERY_KEY:
        return live::StartRecoveryKeyRequest({MakeRegistrationService(settings, settings.recoveryKeyPath), entry.gamertag});
    case Request::REGISTER_FOR_RECOVERY: {
        live::ConsoleRegistration registration;
        registration.service = MakeRegistrationService(settings, settings.consolePath);
        registration.gamertag = entry.gamertag;
        registration.recoveryKey = recoveryKey;
        return live::StartConsoleRegistration(registration);
    }
    case Request::RECOVER_GAMERTAG: {
        // A service with recovery keys takes them in the field of a card's number.
        live::ProfileRecovery recovery;
        recovery.gamertag = entry.gamertag;
        recovery.cardNumber = recoveryKey;
        return live::StartRecoverProfile(recovery);
    }
    case Request::NONE:
        break;
    }
    return live::Result::INVALID_ARGUMENT;
}

live::Result GetRequestResult(Request request)
{
    switch (GetKind(request)) {
    case RequestKind::REGISTRATION:
        return live::GetRegistrationRequestResult();
    case RequestKind::CONSOLE_ACCOUNT:
        return live::GetConsoleAccountRequestResult();
    case RequestKind::PROFILE:
        break;
    }
    return live::GetProfileRequestResult();
}

void CancelRequest(Request request)
{
    switch (GetKind(request)) {
    case RequestKind::REGISTRATION:
        live::CancelRegistrationRequest();
        break;
    case RequestKind::CONSOLE_ACCOUNT:
        live::CancelConsoleAccountRequest();
        break;
    case RequestKind::PROFILE:
        live::CancelProfileRequest();
        break;
    }
}

// --- The words

const char *DescribeWait(Request request)
{
    switch (request) {
    case Request::ASK_REGISTRATION_KEY:
        return "ASKING FOR A REGISTRATION KEY";
    case Request::REGISTER_CONSOLE:
    case Request::REGISTER_FOR_RECOVERY:
        return "REGISTERING THE CONSOLE";
    case Request::CHECK_CONSOLE_ACCOUNT:
        return "CHECKING THE CONSOLE'S ACCOUNT";
    case Request::CHECK_GAMERTAG:
        return "CHECKING THE GAMERTAG";
    case Request::CREATE_GAMERTAG:
        return "CREATING THE GAMERTAG";
    case Request::ASK_RECOVERY_KEY:
        return "ASKING FOR A RECOVERY KEY";
    case Request::RECOVER_GAMERTAG:
        return "RECOVERING THE GAMERTAG";
    case Request::NONE:
        break;
    }
    return "";
}

const char *DescribeCredentials(live::ConsoleCredentials credentials)
{
    switch (credentials) {
    case live::ConsoleCredentials::OK:
        return "SERIAL NUMBER AND ONLINE KEY FOUND";
    case live::ConsoleCredentials::DEVELOPMENT_KIT:
        return "A DEVELOPMENT KIT HAS NONE TO REGISTER";
    case live::ConsoleCredentials::EEPROM_UNREADABLE:
        return "THE EEPROM CANNOT BE READ";
    case live::ConsoleCredentials::SERIAL_NUMBER_UNREADABLE:
        return "THE SERIAL NUMBER CANNOT BE READ";
    case live::ConsoleCredentials::SERIAL_NUMBER_NOT_DIGITS:
        return "THE SERIAL NUMBER IS NOT 12 DIGITS";
    case live::ConsoleCredentials::ONLINE_KEY_UNREADABLE:
        return "THE ONLINE KEY CANNOT BE READ";
    }
    return "";
}

namespace {

// A success, by what the service was asked.
void DescribeSuccess(Request request, const Entry &entry, Outcome *outcome)
{
    switch (request) {
    case Request::ASK_REGISTRATION_KEY:
        // A service need not say what it did with the request.
        switch (live::GetRegistrationRequestOutcome()) {
        case live::RegistrationOutcome::KEY_SENT:
            outcome->title = "REGISTRATION KEY SENT";
            outcome->detail = "IT COMES BY E-MAIL. REGISTER THE CONSOLE WITH IT.";
            return;
        case live::RegistrationOutcome::KEY_SENT_AGAIN:
            outcome->title = "NEW REGISTRATION KEY SENT";
            outcome->detail = "IT COMES BY E-MAIL. THE KEY SENT BEFORE NO LONGER WORKS.";
            return;
        case live::RegistrationOutcome::WAITING_FOR_APPROVAL:
            outcome->title = "REQUEST RECORDED";
            outcome->detail = "THE KEY COMES BY E-MAIL ONCE THE SERVICE'S OPERATOR HAS APPROVED THE REQUEST.";
            return;
        default:
            outcome->title = "REQUEST TAKEN";
            outcome->detail = "THE SERVICE ANSWERS BY E-MAIL.";
            return;
        }
    case Request::REGISTER_CONSOLE:
    case Request::REGISTER_FOR_RECOVERY:
        outcome->title = "CONSOLE REGISTERED";
        outcome->detail = "THE SERVICE KNOWS THIS CONSOLE. CREATE A GAMERTAG NOW.";
        return;
    case Request::CHECK_CONSOLE_ACCOUNT: {
        live::Diagnostics diagnostics = live::GetDiagnostics();
        outcome->title = "CONSOLE ACCOUNT READY";
        outcome->detail = diagnostics.machineAccountCreated         ? "THE SERVICE GAVE THE CONSOLE A NEW ACCOUNT, NOW STORED."
                          : diagnostics.machineAccountRecoveryTried ? "AN ACCOUNT KEPT FROM AN EARLIER SIGN-IN WAS PUT BACK."
                                                                    : "THE SERVICE ACCEPTS THE ACCOUNT STORED ON THIS CONSOLE.";
        return;
    }
    case Request::CHECK_GAMERTAG:
        outcome->title = "GAMERTAG CHECKED";
        return;
    case Request::CREATE_GAMERTAG:
        outcome->title = "GAMERTAG CREATED";
        outcome->detail = entry.gamertag + " IS STORED ON THIS CONSOLE.";
        return;
    case Request::ASK_RECOVERY_KEY:
        // The service gives the same answer for a gamertag it does not know.
        outcome->title = "REQUEST TAKEN";
        outcome->detail = "IF THE SERVICE KNOWS " + entry.gamertag + ", A RECOVERY KEY COMES TO ITS E-MAIL ADDRESS.";
        return;
    case Request::RECOVER_GAMERTAG:
        outcome->title = "GAMERTAG RECOVERED";
        outcome->detail = entry.gamertag + " IS STORED ON THIS CONSOLE.";
        return;
    case Request::NONE:
        return;
    }
}

const char *GetFailureTitle(Request request)
{
    switch (request) {
    case Request::ASK_REGISTRATION_KEY:
    case Request::ASK_RECOVERY_KEY:
        return "NO KEY SENT";
    case Request::REGISTER_CONSOLE:
        return "CONSOLE NOT REGISTERED";
    case Request::CHECK_CONSOLE_ACCOUNT:
        return "ACCOUNT NOT CONFIRMED";
    case Request::CHECK_GAMERTAG:
        return "GAMERTAG NOT AVAILABLE";
    case Request::CREATE_GAMERTAG:
        return "GAMERTAG NOT CREATED";
    default:
        return "GAMERTAG NOT RECOVERED";
    }
}

// The service's meaning of its code, from live_account.ini; empty for a code it does not list.
std::string FindMeaning(uint32_t code, const RegistrationSettings *settings)
{
    if (settings == nullptr)
        return {};
    auto place = std::ranges::find(settings->codes, code, &ServiceCode::code);
    return place == settings->codes.end() ? std::string() : place->meaning;
}

// Why a request failed and what the person can do about it.
std::string DescribeFailure(Request request, live::Result result, const RegistrationSettings *settings)
{
    switch (result) {
    case live::Result::NO_NETWORK:
        return "NO CABLE OR NO NETWORK ADDRESS. CHECK THE NETWORK SETTINGS IN THE DASHBOARD.";
    case live::Result::SERVICE_UNREACHABLE:
        return "THE SERVICE DOES NOT ANSWER. TRY AGAIN LATER.";
    case live::Result::TIMED_OUT:
        return "THE SERVICE TOOK TOO LONG TO ANSWER. TRY AGAIN LATER.";
    case live::Result::CONNECTION_LOST:
        return "THE CONNECTION ENDED BEFORE THE SERVICE ANSWERED. TRY AGAIN.";
    case live::Result::SERVERS_BUSY:
        return "THE SERVICE IS BUSY. TRY AGAIN LATER.";
    case live::Result::SERVICE_NOT_GRANTED:
        return "THE SERVICE DOES NOT OFFER THIS TO THE CONSOLE.";
    case live::Result::INVALID_REPLY:
        return "THE SERVICE'S ANSWER WAS NOT UNDERSTOOD.";
    case live::Result::CONSOLE_NOT_REGISTERED:
        return "THE SERVICE DOES NOT KNOW THIS CONSOLE. REGISTER THE CONSOLE FIRST.";
    case live::Result::CONSOLE_KEYS_REFUSED:
        return "THE SERVICE KNOWS THIS SERIAL NUMBER WITH ANOTHER CONSOLE'S KEYS.";
    case live::Result::NO_CONSOLE_CREDENTIALS:
        return DescribeCredentials(live::GetConsoleCredentialsStatus().credentials);
    case live::Result::KEY_REFUSED:
        return request == Request::REGISTER_FOR_RECOVERY ? "THE RECOVERY KEY IS WRONG OR HAS EXPIRED, OR IT IS ANOTHER GAMERTAG'S."
                                                         : "THE REGISTRATION KEY IS WRONG, HAS EXPIRED OR IS USED UP.";
    case live::Result::FIELD_REFUSED:
        return request == Request::ASK_REGISTRATION_KEY ? "THE SERVICE DOES NOT TAKE THIS E-MAIL ADDRESS." : "THE SERVICE DOES NOT TAKE WHAT WAS TYPED.";
    case live::Result::THROTTLED:
        return live::GetRegistrationRequestOutcome() == live::RegistrationOutcome::TOO_SOON ? "A KEY WAS SENT TO THIS ADDRESS MOMENTS AGO."
                                                                                           : "TOO MANY REQUESTS. TRY AGAIN LATER.";
    case live::Result::CLOCK_SKEW:
        return "THE CONSOLE'S DATE AND TIME ARE WRONG. SET THEM IN THE DASHBOARD.";
    case live::Result::NO_FREE_SLOT:
        return "THE CONSOLE HOLDS EIGHT GAMERTAGS. DELETE ONE FIRST.";
    case live::Result::STORAGE_FAILED:
        return "THE SERVICE HAS THE GAMERTAG, BUT THE CONSOLE COULD NOT STORE IT. RECOVER IT.";
    case live::Result::SERVICE_FAILED: {
        std::string meaning = GetKind(request) == RequestKind::PROFILE ? FindMeaning(live::GetProfileServiceCode(), settings) : std::string();
        return meaning.empty() ? "THE SERVICE REFUSED THE REQUEST." : meaning;
    }
    default:
        return xodk::ui::UpperCase(std::string(live::DescribeResult(result))) + ".";
    }
}

// The number the service answered with: its own code from the accounts service, an HTTP status from the registration
// interface. Empty for a failure that is not the service's answer.
std::string FormatCode(Request request, live::Result result)
{
    char text[40] = "";
    bool isAnswer = result == live::Result::SERVICE_FAILED || result == live::Result::KEY_REFUSED || result == live::Result::CONSOLE_KEYS_REFUSED ||
                    result == live::Result::FIELD_REFUSED || result == live::Result::THROTTLED;
    if (isAnswer && GetKind(request) == RequestKind::PROFILE)
        std::snprintf(text, sizeof(text), "SERVICE CODE 0x%08lX", static_cast<unsigned long>(live::GetProfileServiceCode()));
    else if (isAnswer && GetKind(request) == RequestKind::REGISTRATION)
        std::snprintf(text, sizeof(text), "HTTP STATUS %lu", static_cast<unsigned long>(live::GetRegistrationRequestStatus()));
    return text;
}

}  // namespace

Outcome DescribeEnd(Request request, live::Result result, const Entry &entry, const RegistrationSettings *settings)
{
    Outcome outcome;
    outcome.succeeded = result == live::Result::SUCCESS;
    if (outcome.succeeded) {
        DescribeSuccess(request, entry, &outcome);
        return outcome;
    }
    outcome.title = GetFailureTitle(request);
    outcome.detail = DescribeFailure(request, result, settings);
    outcome.code = FormatCode(request, result);
    if (request == Request::ASK_REGISTRATION_KEY && result == live::Result::THROTTLED)
        outcome.retrySeconds = live::GetRegistrationRetrySeconds();
    return outcome;
}

}  // namespace account
