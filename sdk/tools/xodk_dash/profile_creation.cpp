// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ADD on the XBOX LIVE tab, on plain values (profile_creation.hpp).

#include "profile_creation.hpp"

#include <cstdio>
#include "live_friends.hpp"

namespace dash::profile_creation {

namespace {

bool IsLetterOrDigit(char character)
{
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9');
}

std::string UpperCase(std::string_view text)
{
    std::string upper(text);
    for (char &character : upper) {
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
    }
    return upper;
}

// What the accounts service's codes mean on the screen. The one table of the codes; a code that is not in it is
// shown in hex.
struct CodeMeaning {
    uint32_t code;
    const char *title;
};
constexpr CodeMeaning CODE_MEANINGS[] = {
    {CODE_GAMERTAG_TAKEN, "GAMERTAG TAKEN"},
    {CODE_GAMERTAG_NOT_ALLOWED, "GAMERTAG NOT ALLOWED"},
    {CODE_EMAIL_NOT_VALID, "E-MAIL NOT VALID"},
    {CODE_KEY_NOT_KNOWN, "REGISTRATION KEY NOT VALID"},
    {CODE_KEY_USED, "REGISTRATION KEY ALREADY USED"},
    {CODE_KEY_EXPIRED, "REGISTRATION KEY EXPIRED"},
    {CODE_TOO_MANY_REQUESTS, "TOO MANY REQUESTS, TRY LATER"},
    {CODE_REQUEST_NOT_READABLE, "REQUEST NOT READABLE"},
    {CODE_ACCOUNT_NOT_STORED, "SERVICE ERROR - TRY LATER"},
    {CODE_RECOVERY_KEY_WRONG, "WRONG RECOVERY KEY"},
    {CODE_RECOVERY_KEY_EXPIRED, "RECOVERY KEY EXPIRED"},
    {CODE_NO_SUCH_ACCOUNT, "UNKNOWN GAMERTAG"},
    {CODE_RECOVERY_NUMBER_WRONG, "WRONG RECOVERY KEY"},
};

const CodeMeaning *FindMeaning(uint32_t code)
{
    for (const CodeMeaning &meaning : CODE_MEANINGS) {
        if (meaning.code == code)
            return &meaning;
    }
    return nullptr;
}

}  // namespace

// --- The steps

Path ChoosePath(Answer answer)
{
    return answer == Answer::ACCEPTED ? Path::COMPLETE : Path::REQUEST;
}

Step GetNextStep(Step step, Path path, Answer answer)
{
    bool succeeded = answer == Answer::ACCEPTED;
    switch (step) {
    case Step::ASK_KEY:
        return answer == Answer::ACCEPTED || answer == Answer::DECLINED ? Step::PAGE : Step::DONE;
    case Step::PAGE:
        if (!succeeded)
            return Step::ASK_KEY;
        return path == Path::REQUEST ? Step::REQUESTING : Step::REGISTERING;
    case Step::REGISTERING:
        return succeeded ? Step::CREATING : Step::PAGE;
    case Step::REQUESTING:
    case Step::CREATING:
        return succeeded ? Step::DONE : Step::PAGE;
    case Step::DONE:
        break;
    }
    return Step::DONE;
}

Request GetStepRequest(Step step)
{
    return step == Step::REQUESTING ? Request::REGISTRATION_REQUEST : step == Step::REGISTERING ? Request::CONSOLE_REGISTRATION : Request::CREATION;
}

// --- The pages


std::string FormatKey(std::string_view text, bool withDashes)
{
    constexpr size_t GROUP_DIGITS = 4;
    std::string key;
    size_t digits = 0;
    for (char character : text) {
        if (character < '0' || character > '9')
            continue;
        if (withDashes && digits > 0 && digits % GROUP_DIGITS == 0)
            key += '-';
        key += character;
        digits++;
    }
    return key;
}

const char *GetFieldHint(FieldKind kind)
{
    switch (kind) {
    case FieldKind::GAMERTAG:
        return "1-15 LETTERS, DIGITS, SPACE, UNDERSCORE";
    case FieldKind::EMAIL:
    case FieldKind::EMAIL_CONFIRMATION:
        return "NAME@DOMAIN";
    case FieldKind::REGISTRATION_KEY:
    case FieldKind::RECOVERY_KEY:
        return "16 DIGITS, AS THE SERVICE GAVE IT";
    }
    return "";
}

namespace {

std::string FindGamertagProblem(std::string_view text)
{
    if (text.empty())
        return "GAMERTAG NEEDED";
    if (text.size() > MOST_GAMERTAG_CHARACTERS)
        return "GAMERTAG: MAX 15 CHARACTERS";
    for (char character : text) {
        if (!IsLetterOrDigit(character) && character != ' ' && character != '_')
            return "GAMERTAG: LETTERS, DIGITS, SPACE, UNDERSCORE ONLY";
    }
    if (!IsLetterOrDigit(text.front()))
        return "GAMERTAG: START WITH A LETTER OR DIGIT";
    if (text.back() == ' ')
        return "GAMERTAG: NO SPACE AT THE END";
    if (text.find("  ") != std::string_view::npos)
        return "GAMERTAG: NO DOUBLE SPACE";
    return "";
}

std::string FindEmailProblem(std::string_view text)
{
    if (text.empty())
        return "E-MAIL NEEDED";
    if (text.size() > MOST_EMAIL_BYTES)
        return "E-MAIL: MAX 128 CHARACTERS";
    for (char character : text) {
        if (character <= ' ' || character > '~')
            return "E-MAIL: NO SPACES";
    }
    size_t at = text.find('@');
    if (at == std::string_view::npos || at == 0 || at + 1 == text.size() || text.find('@', at + 1) != std::string_view::npos)
        return "E-MAIL: NEEDS NAME@DOMAIN";
    if (text.find('.', at + 2) == std::string_view::npos || text.back() == '.')
        return "E-MAIL: NEEDS A DOT AFTER @";
    return "";
}

// A key of count characters from its alphabet, of which it needs needed: how many are typed, in the key's unit.
std::string CountKey(size_t count, size_t needed, const char *unit)
{
    return "KEY: " + std::to_string(count) + " OF " + std::to_string(needed) + " " + unit;
}

// A key's problem, the two keys' alike but for the name of the one that is missing. The dashes the keyboard's pattern
// writes between the groups, and spaces, do not count.
std::string FindKeyProblem(std::string_view text, const char *missing)
{
    size_t count = 0;
    for (char character : text) {
        if (character == '-' || character == ' ')
            continue;
        if (character < '0' || character > '9')
            return "KEY: DIGITS ONLY";
        count++;
    }
    if (count == 0)
        return missing;
    return count == KEY_DIGITS ? "" : CountKey(count, KEY_DIGITS, "DIGITS");
}

}  // namespace

std::string GetFieldProblem(FieldKind kind, std::string_view text, std::string_view email)
{
    switch (kind) {
    case FieldKind::GAMERTAG:
        return FindGamertagProblem(text);
    case FieldKind::EMAIL:
        return FindEmailProblem(text);
    case FieldKind::EMAIL_CONFIRMATION:
        return UpperCase(text) == UpperCase(email) ? "" : "ADDRESSES DO NOT MATCH";
    case FieldKind::REGISTRATION_KEY:
        return FindKeyProblem(text, "REGISTRATION KEY NEEDED");
    case FieldKind::RECOVERY_KEY:
        return FindKeyProblem(text, "RECOVERY KEY NEEDED");
    }
    return "";
}

bool IsGamertagAllowed(std::string_view text)
{
    return FindGamertagProblem(text).empty();
}

bool IsEmailAllowed(std::string_view text)
{
    return FindEmailProblem(text).empty();
}

bool IsKeyAllowed(std::string_view text)
{
    return FindKeyProblem(text, "REGISTRATION KEY NEEDED").empty();
}

PageState GetPageState(std::span<const FieldText> fields, int selected)
{
    PageState state;
    std::string_view email;
    for (const FieldText &field : fields) {
        if (field.kind == FieldKind::EMAIL)
            email = field.text;
    }
    state.complete = true;
    for (const FieldText &field : fields) {
        std::string problem = GetFieldProblem(field.kind, field.text, email);
        if (problem.empty())
            continue;
        if (state.complete)
            state.line = problem;
        state.complete = false;
    }
    // An empty field under the highlight is told what it looks like, not what it lacks.
    if (selected >= 0 && selected < static_cast<int>(fields.size())) {
        const FieldText &highlighted = fields[static_cast<size_t>(selected)];
        // The keyboard's pattern leaves a dash after a group: a key of dashes alone is empty.
        if (highlighted.text.find_first_not_of("- ") == std::string_view::npos) {
            state.line = GetFieldHint(highlighted.kind);
            state.isHint = true;
        }
    }
    return state;
}

// --- How a request ended

const char *GetWaitTitle(Request request)
{
    switch (request) {
    case Request::REGISTRATION_REQUEST:
        return "REQUESTING REGISTRATION...";
    case Request::RECOVERY_KEY_REQUEST:
        return "REQUESTING RECOVERY KEY...";
    case Request::CONSOLE_REGISTRATION:
    case Request::RECOVERY_REGISTRATION:
        return "REGISTERING CONSOLE...";
    case Request::CREATION:
        return "CREATING PROFILE...";
    case Request::RECOVERY:
        break;
    }
    return "RECOVERING PROFILE...";
}

Outcome GetSuccess(Request request)
{
    switch (request) {
    case Request::REGISTRATION_REQUEST:
    case Request::RECOVERY_KEY_REQUEST:
        return Outcome::SENT;
    case Request::CONSOLE_REGISTRATION:
    case Request::RECOVERY_REGISTRATION:
        return Outcome::REGISTERED;
    case Request::CREATION:
        return Outcome::CREATED;
    case Request::RECOVERY:
        break;
    }
    return Outcome::RECOVERED;
}

bool IsInformation(Outcome outcome)
{
    return outcome == Outcome::SENT || outcome == Outcome::KEY_SENT || outcome == Outcome::KEY_SENT_AGAIN || outcome == Outcome::REGISTERED ||
           outcome == Outcome::CREATED || outcome == Outcome::RECOVERED;
}

namespace {

// english through the screen's translator, when there is one.
std::string TranslateWord(Translate translate, const char *english)
{
    return std::string(translate != nullptr ? translate(english) : std::string_view(english));
}

}  // namespace

std::string DescribeOutcome(Request request, Outcome outcome, uint32_t serviceCode, std::string_view gamertag)
{
    bool sealed = request != Request::CREATION && request != Request::RECOVERY;
    bool recovery = request == Request::RECOVERY_KEY_REQUEST || request == Request::RECOVERY_REGISTRATION || request == Request::RECOVERY;
    switch (outcome) {
    case Outcome::SENT:
        // The service does not say whether the gamertag exists.
        return recovery ? "RECOVERY KEY SENT TO " + UpperCase(gamertag) + " EMAIL" : "REQUEST SENT";
    case Outcome::KEY_SENT:
        return "REGISTRATION KEY SENT";
    case Outcome::KEY_SENT_AGAIN:
        return KEY_SENT_AGAIN_TEXT;
    case Outcome::REGISTERED:
        return "CONSOLE REGISTERED";
    case Outcome::CREATED:
        return "PROFILE " + UpperCase(gamertag) + " CREATED";
    case Outcome::RECOVERED:
        return "PROFILE " + UpperCase(gamertag) + " RECOVERED";
    case Outcome::SERVICE_REFUSED: {
        char text[48];
        if (sealed) {
            std::snprintf(text, sizeof(text), "SERVICE REFUSED (HTTP %lu)", static_cast<unsigned long>(serviceCode));
            return text;
        }
        if (const CodeMeaning *meaning = FindMeaning(serviceCode))
            return meaning->title;
        std::snprintf(text, sizeof(text), "SERVICE REFUSED (0x%08lX)", static_cast<unsigned long>(serviceCode));
        return text;
    }
    case Outcome::KEY_REFUSED:
        // The service says no more: a registration key is unknown, expired or used up, or its consoles are.
        return recovery ? "WRONG RECOVERY KEY" : "REGISTRATION KEY NOT VALID";
    case Outcome::CONSOLE_KEYS_REFUSED:
        return "CONSOLE REFUSED BY THE SERVICE";
    case Outcome::THROTTLED:
        return "TOO MANY REQUESTS, TRY LATER";
    case Outcome::TOO_SOON:
        return TOO_SOON_TEXT;
    case Outcome::FIELD_REFUSED:
        if (request == Request::REGISTRATION_REQUEST)
            return "E-MAIL NOT VALID";
        return request == Request::RECOVERY_KEY_REQUEST ? "GAMERTAG NOT VALID" : "REQUEST NOT VALID";
    case Outcome::CONSOLE_NOT_REGISTERED:
        return "CONSOLE REGISTRATION FAILED";
    case Outcome::CLOCK_SKEW:
        return "CONSOLE CLOCK WRONG";
    case Outcome::NO_FREE_SLOT:
        return "NO FREE PROFILE SLOT";
    case Outcome::NO_NETWORK:
        return "NO NETWORK";
    case Outcome::SERVICE_UNREACHABLE:
        return "SERVICE NOT REACHABLE";
    case Outcome::TIMED_OUT:
        return "TIMED OUT";
    case Outcome::STORAGE_FAILED:
        return "PROFILE NOT STORED";
    case Outcome::BUSY:
        return "SIGN-IN UNDER WAY";
    case Outcome::CANCELLED:
        return "CANCELLED";
    case Outcome::INVALID_REPLY:
        return "SERVICE REPLY NOT UNDERSTOOD";
    case Outcome::NO_CONSOLE_CREDENTIALS:
        return "CONSOLE HAS NO CREDENTIALS";
    case Outcome::NO_SERVICE_ADDRESS:
        return "REGISTRATION UNAVAILABLE";
    case Outcome::FAILED:
        break;
    }
    return "FAILED";
}

Outcome FindOutcome(Request request, xodk::live::Result result, xodk::live::RegistrationOutcome said)
{
    using xodk::live::RegistrationOutcome;
    using xodk::live::Result;
    if (request == Request::REGISTRATION_REQUEST && result == Result::SUCCESS && said == RegistrationOutcome::KEY_SENT)
        return Outcome::KEY_SENT;
    if (request == Request::REGISTRATION_REQUEST && result == Result::SUCCESS && said == RegistrationOutcome::KEY_SENT_AGAIN)
        return Outcome::KEY_SENT_AGAIN;
    if (request == Request::REGISTRATION_REQUEST && result == Result::THROTTLED && said == RegistrationOutcome::TOO_SOON)
        return Outcome::TOO_SOON;
    switch (result) {
    case Result::SUCCESS:
        return GetSuccess(request);
    case Result::SERVICE_FAILED:
        return Outcome::SERVICE_REFUSED;
    case Result::KEY_REFUSED:
        return Outcome::KEY_REFUSED;
    case Result::CONSOLE_KEYS_REFUSED:
        return Outcome::CONSOLE_KEYS_REFUSED;
    case Result::THROTTLED:
        return Outcome::THROTTLED;
    case Result::FIELD_REFUSED:
        return Outcome::FIELD_REFUSED;
    case Result::CONSOLE_NOT_REGISTERED:
        return Outcome::CONSOLE_NOT_REGISTERED;
    case Result::CLOCK_SKEW:
        return Outcome::CLOCK_SKEW;
    case Result::NO_CONSOLE_CREDENTIALS:
        return Outcome::NO_CONSOLE_CREDENTIALS;
    case Result::NO_FREE_SLOT:
        return Outcome::NO_FREE_SLOT;
    case Result::NO_NETWORK:
        return Outcome::NO_NETWORK;
    case Result::SERVICE_UNREACHABLE:
    case Result::SERVICE_NOT_GRANTED:
    case Result::CONNECTION_LOST:
    case Result::SERVERS_BUSY:
        return Outcome::SERVICE_UNREACHABLE;
    case Result::TIMED_OUT:
        return Outcome::TIMED_OUT;
    case Result::STORAGE_FAILED:
        return Outcome::STORAGE_FAILED;
    case Result::BUSY:
        return Outcome::BUSY;
    case Result::CANCELLED:
        return Outcome::CANCELLED;
    case Result::INVALID_REPLY:
        return Outcome::INVALID_REPLY;
    default:
        break;
    }
    return Outcome::FAILED;
}

std::string DescribeAdvice(Request request, Outcome outcome, Translate translate)
{
    if (outcome == Outcome::SENT && request == Request::REGISTRATION_REQUEST)
        return TranslateWord(translate, KEY_AFTER_APPROVAL_TEXT) + "\n" + TranslateWord(translate, COME_BACK_TEXT);
    if (outcome == Outcome::KEY_SENT || outcome == Outcome::KEY_SENT_AGAIN)
        return TranslateWord(translate, COME_BACK_TEXT);
    if (outcome == Outcome::SENT)
        return "VALID 15 MINUTES";
    if (outcome == Outcome::CLOCK_SKEW)
        return "SET THE DATE AND TIME";
    // The account is at the service and not on the console.
    return outcome == Outcome::STORAGE_FAILED ? "RECOVER IT" : "";
}

std::string FormatKeySent(std::string_view pattern, std::string_view email, float width, float (*measure)(std::string_view text))
{
    std::string line;
    live_friends::FillPattern(pattern, email, line);
    if (measure == nullptr || measure(line) <= width)
        return line;
    // The longest start of the address that fits with ".." after it, and one character of it at least; a UTF-8
    // character is kept or dropped whole.
    std::string shortened;
    std::string cut;
    for (size_t kept = email.size(); kept-- > 1;) {
        if ((static_cast<unsigned char>(email[kept]) & 0xC0) == 0x80)
            continue;
        cut.assign(email.substr(0, kept));
        cut += "..";
        live_friends::FillPattern(pattern, cut, shortened);
        if (measure(shortened) <= width)
            return shortened;
    }
    return line;
}

namespace {

// Why the console has no credentials, as the screen says it.
std::string DescribeConsole(const xodk::live::ConsoleCredentialsStatus &console)
{
    using xodk::live::ConsoleCredentials;
    switch (console.credentials) {
    case ConsoleCredentials::DEVELOPMENT_KIT:
        return "DEVELOPMENT KIT: CANNOT REGISTER";
    case ConsoleCredentials::SERIAL_NUMBER_UNREADABLE:
        return "CONSOLE SERIAL NOT READABLE";
    case ConsoleCredentials::SERIAL_NUMBER_NOT_DIGITS:
        return "CONSOLE SERIAL IS NOT 12 DIGITS";
    case ConsoleCredentials::ONLINE_KEY_UNREADABLE:
        return "ONLINE KEY NOT READABLE";
    case ConsoleCredentials::EEPROM_UNREADABLE: {
        char text[40];
        std::snprintf(text, sizeof(text), "EEPROM READ FAILED (0x%08lX)", static_cast<unsigned long>(console.kernelStatus));
        return text;
    }
    case ConsoleCredentials::OK:
        break;
    }
    return "CONSOLE HAS NO CREDENTIALS";
}

}  // namespace

std::string DescribeFailure(Request request, Outcome outcome, const RequestFacts &facts, std::string_view gamertag)
{
    if (outcome == Outcome::NO_CONSOLE_CREDENTIALS)
        return DescribeConsole(facts.console);
    if (outcome == Outcome::FAILED)
        return facts.description.empty() ? "FAILED: NO REASON GIVEN" : "FAILED: " + UpperCase(facts.description);
    if (outcome == Outcome::TOO_SOON) {
        if (facts.retrySeconds == 0)
            return TranslateWord(facts.translate, TOO_SOON_TEXT);
        std::string wait;
        live_friends::FillPattern(TranslateWord(facts.translate, TOO_SOON_PATTERN), std::to_string(facts.retrySeconds), wait);
        return wait;
    }
    return DescribeOutcome(request, outcome, facts.serviceCode, gamertag);
}

std::string DescribeCodes(Request request, const RequestFacts &facts)
{
    bool sealed = request != Request::CREATION && request != Request::RECOVERY;
    char text[80];
    std::snprintf(text, sizeof(text), "STATUS %lu CODE 0x%08lX DETAIL 0x%08lX KDC %ld", static_cast<unsigned long>(sealed ? facts.serviceCode : 0),
                  static_cast<unsigned long>(sealed ? 0 : facts.serviceCode), static_cast<unsigned long>(facts.detailCode),
                  static_cast<long>(facts.ticketServerError));
    return text;
}

const char *GetStepName(Request request)
{
    switch (request) {
    case Request::REGISTRATION_REQUEST:
        return "registration request";
    case Request::RECOVERY_KEY_REQUEST:
        return "recovery key request";
    case Request::CONSOLE_REGISTRATION:
    case Request::RECOVERY_REGISTRATION:
        return "console registration";
    case Request::CREATION:
        return "profile creation";
    case Request::RECOVERY:
        break;
    }
    return "profile recovery";
}

const char *GetFailureTitle(Request request)
{
    switch (request) {
    case Request::REGISTRATION_REQUEST:
        return "REGISTRATION REQUEST FAILED";
    case Request::RECOVERY_KEY_REQUEST:
        return "RECOVERY KEY REQUEST FAILED";
    case Request::CONSOLE_REGISTRATION:
    case Request::RECOVERY_REGISTRATION:
        return "CONSOLE REGISTRATION FAILED";
    case Request::CREATION:
        return "PROFILE NOT CREATED";
    case Request::RECOVERY:
        break;
    }
    return "PROFILE NOT RECOVERED";
}

Notice ComposeNotice(Request request, Outcome outcome, const RequestFacts &facts, std::string_view gamertag)
{
    Notice notice;
    const std::string advice = DescribeAdvice(request, outcome, facts.translate);
    if (IsInformation(outcome)) {
        if (outcome == Outcome::KEY_SENT && !facts.email.empty()) {
            notice.title = FormatKeySent(TranslateWord(facts.translate, KEY_SENT_PATTERN), facts.email, facts.lineWidth, facts.measure);
            notice.keepsCase = true;
        } else if (outcome == Outcome::KEY_SENT_AGAIN) {
            notice.title = TranslateWord(facts.translate, KEY_SENT_AGAIN_TEXT);
        } else {
            notice.title = DescribeOutcome(request, outcome, facts.serviceCode, gamertag);
        }
        notice.detail = advice;
        return notice;
    }
    if (outcome == Outcome::CANCELLED) {
        notice.title = "CANCELLED";
        return notice;
    }
    notice.title = GetFailureTitle(request);
    // A reason in the title's own words (a console registration the service refused) is said once, by the title.
    notice.detail = DescribeFailure(request, outcome, facts, gamertag);
    if (notice.detail == notice.title)
        notice.detail.clear();
    if (!advice.empty())
        notice.detail += (notice.detail.empty() ? "" : "\n") + advice;
    return notice;
}

std::string FormatSuccessLog(Request request, Outcome outcome, std::string_view gamertag)
{
    // A request for a registration has no gamertag: the line names none.
    const std::string who = gamertag.empty() ? std::string("registration") : "profile " + std::string(gamertag);
    return "Xbox Live " + who + ": " + DescribeOutcome(request, outcome, 0, gamertag);
}

std::string FormatFailureLog(Request request, Outcome outcome, const RequestFacts &facts, std::string_view gamertag)
{
    std::string line = std::string("Xbox Live ") + GetStepName(request);
    if (!gamertag.empty())
        line += " of " + std::string(gamertag);
    line += outcome == Outcome::CANCELLED ? " cancelled: " : " failed: ";
    line += facts.description.empty() ? std::string("no reason given") : std::string(facts.description);
    line += " (" + DescribeFailure(request, outcome, facts, gamertag) + ")";
    return line;
}

}  // namespace dash::profile_creation
