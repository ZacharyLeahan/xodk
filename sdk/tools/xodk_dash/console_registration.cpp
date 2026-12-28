// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Registering the console at a service over the service's web interface (console_registration.hpp).

#include "console_registration.hpp"

#include <optional>
#include <span>
#include <xodk/runtime/files/json.hpp>
#include "live_services.hpp"

namespace dash::console_registration {

namespace json = xodk::runtime::files::json;

namespace {

// The services that register a console over a web interface of their own.
constexpr Endpoint ENDPOINTS[] = {
    {"xb.live", "online.xb.live", 443, "/api/v1/xbox",
     {{{Value::SERIAL_NUMBER, "serial_number"}, {Value::NETWORK_ADDRESS, "mac_address"}, {Value::ONLINE_KEY, "online_key"},
       {Value::HARD_DISK_KEY, "hdd_key"}, {Value::GAMERTAGS, "gamertags"}}},
     false, "machine_account_key", "machine_xuid", "xuid", 422, nullptr, 0, "passport.net", false, false, 0},
    {"insignia.live", "insignia.live", 443, "/api/v1/xbox",
     {{{Value::SERIAL_NUMBER, "serial_number"}, {Value::HARD_DISK_KEY, "hdd_key"}, {Value::ONLINE_KEY, "online_key"}}},
     true, nullptr, nullptr, nullptr, 422, "errors", 429, "", true, true, 3000},
};

constexpr int STATUS_OK = 200;

std::string UpperCase(std::string_view text)
{
    std::string upper(text);
    for (char &character : upper) {
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
    }
    return upper;
}

// Bytes as pairs of hexadecimal digits, with separator between the pairs when it is not 0.
std::string FormatHex(std::span<const uint8_t> bytes, char separator, bool upperCase)
{
    const char *DIGITS = upperCase ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string text;
    for (size_t index = 0; index < bytes.size(); index++) {
        if (index > 0 && separator != '\0')
            text += separator;
        text += DIGITS[bytes[index] >> 4];
        text += DIGITS[bytes[index] & 0x0F];
    }
    return text;
}

// The value of a hexadecimal digit, or none.
std::optional<uint8_t> ReadHexDigit(char character)
{
    if (character >= '0' && character <= '9')
        return static_cast<uint8_t>(character - '0');
    if (character >= 'a' && character <= 'f')
        return static_cast<uint8_t>(character - 'a' + 10);
    if (character >= 'A' && character <= 'F')
        return static_cast<uint8_t>(character - 'A' + 10);
    return std::nullopt;
}

// A key as 32 hexadecimal digits; false for any other text.
bool ReadKey(std::string_view text, std::array<uint8_t, 16> *key)
{
    if (text.size() != 2 * key->size())
        return false;
    for (size_t index = 0; index < key->size(); index++) {
        std::optional<uint8_t> high = ReadHexDigit(text[2 * index]);
        std::optional<uint8_t> low = ReadHexDigit(text[2 * index + 1]);
        if (!high.has_value() || !low.has_value())
            return false;
        (*key)[index] = static_cast<uint8_t>(*high << 4 | *low);
    }
    return true;
}

// A machine's id: a number, or a string of decimal digits, or of hexadecimal digits after "0x". 0 for anything else.
uint64_t ReadMachineId(const json::Value &value)
{
    if (value.GetType() == json::ValueType::INTEGER)
        return value.GetUnsignedValue(0);
    if (value.GetType() != json::ValueType::STRING)
        return 0;
    const std::string text = value.GetStringValue("");
    bool hexadecimal = text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
    std::string_view digits = std::string_view(text).substr(hexadecimal ? 2 : 0);
    if (digits.empty() || digits.size() > (hexadecimal ? 16U : 20U))
        return 0;
    uint64_t id = 0;
    for (char character : digits) {
        std::optional<uint8_t> digit = ReadHexDigit(character);
        if (!digit.has_value() || (!hexadecimal && *digit > 9))
            return 0;
        uint64_t next = id * (hexadecimal ? 16 : 10) + *digit;
        if (!hexadecimal && next < id)
            return 0;
        id = next;
    }
    return id;
}

// The first text of a refusal: the member's values (an object's) or elements (an array's), each a string or a list of
// strings. Empty when there is none, or it is longer than the log repeats.
std::string FindRejection(const json::Value &texts)
{
    bool object = texts.GetType() == json::ValueType::OBJECT;
    for (size_t index = 0; index < texts.CountItems(); index++) {
        json::Value item = object ? texts.GetMemberValueAt(index) : texts.GetElement(index);
        if (item.GetType() == json::ValueType::ARRAY)
            item = item.GetElement(0);
        std::string text = item.GetStringValue("");
        if (!text.empty())
            return text.size() <= MOST_REJECTION_CHARACTERS ? text : std::string();
    }
    return "";
}

// A reply's body as JSON: the text from its first brace to its last, which leaves a chunked body's size lines out.
bool ParseBody(std::string_view reply, json::Document *document)
{
    size_t bodyStart = reply.find("\r\n\r\n");
    if (bodyStart == std::string_view::npos)
        return false;
    std::string_view body = reply.substr(bodyStart + 4);
    size_t first = body.find('{');
    size_t last = body.rfind('}');
    if (first == std::string_view::npos || last == std::string_view::npos || last < first)
        return false;
    return json::Document::ParseText(body.substr(first, last - first + 1), json::ParseOptions{}, document, nullptr) == json::Result::SUCCESS;
}

}  // namespace

// --- The services

const Endpoint *FindEndpoint(std::string_view domain)
{
    for (const Endpoint &endpoint : ENDPOINTS) {
        if (live_services::IsSameDomain(endpoint.domain, domain))
            return &endpoint;
    }
    return nullptr;
}

bool NeedsRegistration(std::string_view serviceDomain, xodk::live::Result setupResult, bool alreadyAsked)
{
    return ENABLED && !alreadyAsked && setupResult == xodk::live::Result::CONSOLE_NOT_REGISTERED && FindEndpoint(serviceDomain) != nullptr;
}

// --- The request

std::vector<std::string> ListGamertags(const std::vector<live_profiles::Profile> &profiles, std::string_view serviceDomain)
{
    std::vector<std::string> gamertags;
    for (const live_profiles::Profile &profile : profiles) {
        if (profile.verified && live_services::IsSameDomain(profile.domain, serviceDomain))
            gamertags.push_back(profile.gamertag);
    }
    return gamertags;
}

Outcome CheckConsole(const Endpoint &endpoint, const ConsoleValues &console)
{
    bool digits = true;
    for (char character : console.serialNumber)
        digits = digits && character >= '0' && character <= '9';
    if (endpoint.needsSerialDigits && !digits)
        return Outcome::SERIAL_NUMBER_NOT_TAKEN;
    if (endpoint.needsHardDiskKey && console.hardDiskKey == std::array<uint8_t, 16>{})
        return Outcome::HARD_DISK_KEY_NOT_TAKEN;
    return Outcome::REGISTERED;
}

std::string BuildBody(const Endpoint &endpoint, const ConsoleValues &console, const std::vector<std::string> &gamertags)
{
    json::Document document = json::Document::CreateObjectDocument();
    json::Value root = document.GetRoot();
    bool built = true;
    for (const Member &member : endpoint.members) {
        json::Result set = json::Result::SUCCESS;
        switch (member.value) {
        case Value::NONE:
            break;
        case Value::SERIAL_NUMBER:
            set = root.SetStringMember(member.name, std::string_view(console.serialNumber.data(), console.serialNumber.size()));
            break;
        case Value::NETWORK_ADDRESS:
            set = root.SetStringMember(member.name, FormatHex(console.networkAddress, ':', endpoint.upperCaseHex));
            break;
        case Value::ONLINE_KEY:
            set = root.SetStringMember(member.name, FormatHex(console.storedOnlineKey, '\0', endpoint.upperCaseHex));
            break;
        case Value::HARD_DISK_KEY:
            set = root.SetStringMember(member.name, FormatHex(console.hardDiskKey, '\0', endpoint.upperCaseHex));
            break;
        case Value::GAMERTAGS: {
            json::Value names = root.SetArrayMember(member.name);
            for (const std::string &gamertag : gamertags)
                built = built && names.AppendString(gamertag) == json::Result::SUCCESS;
            break;
        }
        }
        built = built && set == json::Result::SUCCESS;
    }
    std::string body;
    if (!built || document.WriteText(json::Formatting::COMPACT, &body) != json::Result::SUCCESS)
        return "";
    return body;
}

std::string BuildRequest(const Endpoint &endpoint, std::string_view dashVersion, std::string_view body)
{
    std::string request = std::string("POST ") + endpoint.path + " HTTP/1.1\r\nHost: " + endpoint.host + "\r\nUser-Agent: XODK-Dash/" +
                          std::string(dashVersion) + "\r\nAccept: application/json\r\nContent-Type: application/json\r\nContent-Length: " +
                          std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
    request += body;
    return request;
}

// --- The reply

int ParseStatus(std::string_view reply)
{
    constexpr std::string_view VERSION_PREFIX = "HTTP/1.";
    constexpr size_t STATUS_OFFSET = VERSION_PREFIX.size() + 2;
    constexpr size_t STATUS_DIGITS = 3;
    if (!reply.starts_with(VERSION_PREFIX) || reply.size() < STATUS_OFFSET + STATUS_DIGITS || reply[STATUS_OFFSET - 1] != ' ')
        return 0;
    int status = 0;
    for (char character : reply.substr(STATUS_OFFSET, STATUS_DIGITS)) {
        if (character < '0' || character > '9')
            return 0;
        status = status * 10 + (character - '0');
    }
    return status;
}

Reply ParseReply(const Endpoint &endpoint, std::string_view reply)
{
    Reply parsed;
    parsed.status = ParseStatus(reply);
    if (parsed.status == 0) {
        parsed.outcome = Outcome::REPLY_NOT_UNDERSTOOD;
        return parsed;
    }
    json::Document document;
    if (parsed.status == endpoint.keysRejectedStatus) {
        parsed.outcome = Outcome::KEYS_REJECTED;
        if (endpoint.rejectionTextsName != nullptr && ParseBody(reply, &document))
            parsed.rejection = FindRejection(document.GetRoot().GetMember(endpoint.rejectionTextsName));
        return parsed;
    }
    if (endpoint.tooManyRequestsStatus != 0 && parsed.status == endpoint.tooManyRequestsStatus) {
        parsed.outcome = Outcome::TOO_MANY_REQUESTS;
        return parsed;
    }
    if (parsed.status != STATUS_OK) {
        parsed.outcome = Outcome::OTHER_STATUS;
        return parsed;
    }
    // A service whose reply gives no account is judged by its status alone.
    if (endpoint.machineKeyName == nullptr) {
        parsed.outcome = Outcome::REGISTERED;
        return parsed;
    }
    parsed.outcome = Outcome::REPLY_NOT_UNDERSTOOD;
    if (!ParseBody(reply, &document))
        return parsed;
    json::Value root = document.GetRoot();
    uint64_t id = ReadMachineId(root.GetMember(endpoint.machineIdName));
    if (id == 0)
        id = ReadMachineId(root.GetMember(endpoint.otherMachineIdName));
    std::array<uint8_t, 16> key{};
    bool hasKey = ReadKey(root.GetMember(endpoint.machineKeyName).GetStringValue(""), &key) && key != std::array<uint8_t, 16>{};
    if (id != 0 && hasKey) {
        parsed.outcome = Outcome::REGISTERED;
        parsed.machineId = id;
        parsed.machineKey = key;
    }
    key.fill(0);
    return parsed;
}

// --- The steps

Next GetNextStep(Step step, const StepEnd &end, std::string_view serviceDomain)
{
    bool refused = end.result == xodk::live::Result::CONSOLE_NOT_REGISTERED;
    switch (step) {
    case Step::SETTING_UP:
        return Next{NeedsRegistration(serviceDomain, end.result, false) ? Step::REGISTERING : Step::DONE, false};
    case Step::REGISTERING:
        return Next{end.outcome == Outcome::REGISTERED ? Step::SETTING_UP_AGAIN : Step::DONE, false};
    case Step::SETTING_UP_AGAIN: {
        const Endpoint *endpoint = FindEndpoint(serviceDomain);
        if (!refused || endpoint == nullptr)
            return Next{Step::DONE, false};
        bool givesAccount = endpoint->machineKeyName != nullptr;
        return Next{Step::PROVING, givesAccount, givesAccount ? 0 : endpoint->proofWaitMilliseconds};
    }
    case Step::PROVING:
    case Step::DONE:
        break;
    }
    return Next{Step::DONE, false};
}

// --- The texts

std::string FormatBusyText(std::string_view serviceName)
{
    return "REGISTERING CONSOLE WITH " + UpperCase(serviceName) + "...";
}

std::string DescribeStart(std::string_view serviceName)
{
    return "registering this console with " + std::string(serviceName);
}

std::string DescribeOutcome(const Reply &reply, std::string_view serviceName)
{
    std::string service(serviceName);
    switch (reply.outcome) {
    case Outcome::REGISTERED:
        return service + " registered this console";
    case Outcome::KEYS_REJECTED:
        return reply.rejection.empty() ? service + " rejected this console's keys" : service + ": " + reply.rejection;
    case Outcome::TOO_MANY_REQUESTS:
        return service + ": too many requests, try later";
    case Outcome::HARD_DISK_KEY_NOT_TAKEN:
        return service + " does not take this console's hard disk key";
    case Outcome::SERIAL_NUMBER_NOT_TAKEN:
        return service + " does not take this console's serial number";
    case Outcome::NOT_REACHABLE:
        return service + "'s registration not reachable";
    case Outcome::CERTIFICATE_NOT_ACCEPTED:
        return service + "'s certificate not accepted";
    case Outcome::CERTIFICATES_NOT_READABLE:
        return "certificate list not readable, restart XODK Dash";
    case Outcome::OTHER_STATUS:
        return service + "'s registration answered " + std::to_string(reply.status);
    case Outcome::REPLY_NOT_UNDERSTOOD:
        return service + "'s registration reply not understood";
    case Outcome::CANCELLED:
        break;
    }
    return "registration with " + service + " cancelled";
}

std::string DescribeNoAccountYet(std::string_view serviceName)
{
    return std::string(serviceName) + " accepted the registration and gave no account yet";
}

}  // namespace dash::console_registration
