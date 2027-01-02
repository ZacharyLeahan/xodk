// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Live profiles test: a dashboard's profile requests (<xodk/live/profiles.hpp>) against the online service the
// console's network settings lead to (or the one whose DNS server the build names, LIVE_PROFILES_DNS), through the
// public API alone. It checks what a dashboard sees: a sign-in of the console alone that reaches the accounts service,
// a gamertag check, a creation whose profile is stored, listed and signs in, the service's refusal of the same
// gamertag and of a gamertag it does not take, a recovery the service refuses and one it grants, and the profile's
// removal. A service that makes the recovery's proof itself at the creation is tested in two runs: the first creates
// and keeps the profile, the proof is put into the settings file, and the second recovers and removes it (the
// settings' stage). A service that creates an account only for a registration it approved, and mails a recovery's
// key, is tested in four runs with the operator's part between them: request (the registration is asked for with an
// e-mail address and no gamertag, and answered with the service's code for a request it took), complete (the
// creations with the registration's key, as many as one key makes), request_recovery (a recovery without a proof,
// which the service answers with its code for a key it sent) and recover. The codes those runs expect are settings,
// with defaults. A service that also knows a console only once the console was registered over its sealed interface
// (<xodk/live/registration.hpp>) is tested in four more: unregistered (what a console it does not know is told and
// may ask), register_create (the console's registration with the key, then the creations), recover_chain_request and
// recover_chain (a recovery key asked for and used with the profile off the console). Each check prints PASS or FAIL
// to the debug output ("live_profiles: PASS ...") and the run ends with "live_profiles: done, N passed, M failed". A service's refusal is printed as its code, a number: the service
// chooses its codes. No key and no pass code is printed.
//
// What is created and recovered comes from live_profiles.ini beside the XBE (live_profiles.ini.example names its
// keys). The run creates an account at the service, and writes to the console as a dashboard does: the machine
// account's configuration sector, a user's account slot, which the last check frees again, the ticket cache files
// and, when a server says the clock is off, the clock.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
namespace ini = xodk::runtime::files::ini;
namespace live = xodk::live;
namespace network = xodk::network;

namespace {

int passed = 0;
int failed = 0;

void Check(bool good, const char *check, const char *format, ...) __attribute__((format(printf, 3, 4)));

void Check(bool good, const char *check, const char *format, ...)
{
    char detail[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    if (good)
        passed++;
    else
        failed++;
    status::Report(good ? status::Verdict::PASS : status::Verdict::FAIL, "live_profiles: %s %s (%s)\n", good ? "PASS" : "FAIL", check, detail);
}

void Info(const char *format, ...) __attribute__((format(printf, 1, 2)));

void Info(const char *format, ...)
{
    char text[384];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    status::Report(status::Verdict::INFO, "live_profiles: INFO %s\n", text);
}

// --- The settings

constexpr char SETTINGS_PATH[] = "D:\\live_profiles.ini";

// The stages of a run: every check, the checks up to the refused creations with the profile kept on the console, or
// the recovery and the removal of the profile an earlier run kept.
constexpr char STAGE_ALL[] = "all";
constexpr char STAGE_CREATE[] = "create";
constexpr char STAGE_RECOVER[] = "recover";
// The stages for a service that approves registrations: the registration's request, the creation with its key (the
// profile stays on the console), and the request for a recovery's key; recover is the last of them too.
constexpr char STAGE_REQUEST[] = "request";
constexpr char STAGE_COMPLETE[] = "complete";
constexpr char STAGE_REQUEST_RECOVERY[] = "request_recovery";
// The stages for a service that gives a machine account only to consoles registered over its sealed interface
// (<xodk/live/registration.hpp>): what a console the service does not know is told, the console's registration with
// the creations, the request for a recovery's key with the profile off the console, and the recovery with that key.
constexpr char STAGE_UNREGISTERED[] = "unregistered";
constexpr char STAGE_REGISTER_CREATE[] = "register_create";
constexpr char STAGE_RECOVER_CHAIN_REQUEST[] = "recover_chain_request";
constexpr char STAGE_RECOVER_CHAIN[] = "recover_chain";

// The card number of the recovery that must be refused, when the settings name neither one nor a wrong postal code.
constexpr char WRONG_CARD_NUMBER[] = "0000-WRONG-PROOF";

// The codes the service is expected to refuse with in the stages of an approved registration.
struct ExpectedCodes {
    uint32_t registrationTaken = 0;     // a creation without a key and with an e-mail address: the request was taken
    uint32_t emailMissing = 0;          // a creation without a key and without an e-mail address the service takes
    uint32_t gamertagNotAllowed = 0;    // a creation of the gamertag the service does not take
    uint32_t wrongRegistrationKey = 0;  // a creation with a key the service did not issue
    uint32_t usedRegistrationKey = 0;   // a creation with a key that made all its accounts already
    uint32_t gamertagTaken = 0;         // or the service's other answer to that: the gamertag exists
    uint32_t recoveryKeySent = 0;       // a recovery without a proof: the service sent a key
    uint32_t wrongProof = 0;            // the recovery with a wrong proof; 0: any failure code
};

// What the run creates and recovers.
struct Settings {
    std::string gamertag;
    std::string refusedGamertag;
    std::string voucher;
    std::string email;
    uint8_t countryId = 0;
    std::string telephonePrefix;
    std::string telephoneNumber;
    std::string telephoneExtension;
    std::string postalCode;
    std::string cardHolder;
    std::string cardNumber;
    std::string wrongPostalCode;
    std::string wrongCardNumber;
    std::string stage;
    std::string recoveredGamertag;
    std::string wrongRegistrationKey;
    std::string invalidEmail;
    unsigned accountsPerKey = 0;

    // The service's sealed registration interface.
    std::string serviceHost;
    uint16_t servicePort = 0;
    std::string registrationRequestPath;
    std::string recoveryKeyRequestPath;
    std::string consoleRegistrationPath;
    std::string publicKeyFile;
    std::string publicKey;  // the file's bytes: PEM text or DER

    std::string gamertagPattern;  // the gamertag as the settings write it, with its *
    unsigned clockDigits = 0;     // what the * stands for in the first gamertag
    ExpectedCodes codes;
};

// The gamertag of the run's account of this number: the settings' own for the first, and for the others the digits
// its * stands for counted on, or the number as its last character when it has no *.
std::string MakeGamertag(const Settings &settings, unsigned number)
{
    if (number == 0)
        return settings.gamertag;
    std::string gamertag = settings.gamertagPattern;
    size_t star = gamertag.find('*');
    if (star == std::string::npos) {
        gamertag.resize(std::min(gamertag.size(), live::GAMERTAG_BYTES - 2));
        gamertag.push_back(static_cast<char>('0' + number % 10));
        return gamertag;
    }
    char digits[8];
    std::snprintf(digits, sizeof(digits), "%05u", (settings.clockDigits + number) % 100000);
    gamertag.replace(star, 1, digits);
    return gamertag;
}

// A code of the settings' [codes] section, in hexadecimal with its 0x or in decimal; fallback when the key is absent
// or empty.
uint32_t ReadCode(const ini::Document &document, const char *key, uint32_t fallback)
{
    std::string text = document.GetStringValue("codes", key, "");
    if (text.empty())
        return fallback;
    return static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 0));
}

// Reads the settings file. A * in the gamertag becomes five digits of the console's clock, so that each run creates a
// new account. False when the file cannot be read.
bool LoadSettings(Settings *settings)
{
    ini::Document document;
    ini::Result loaded = ini::Document::LoadFile(SETTINGS_PATH, &document);
    Check(loaded == ini::Result::SUCCESS, "the settings file is read", "%s: %s", SETTINGS_PATH, ini::DescribeResult(loaded));
    if (loaded != ini::Result::SUCCESS)
        return false;
    settings->gamertag = document.GetStringValue("profile", "gamertag", "");
    settings->refusedGamertag = document.GetStringValue("profile", "refused_gamertag", "");
    settings->voucher = document.GetStringValue("profile", "voucher", "");
    settings->email = document.GetStringValue("profile", "email", "");
    settings->countryId = static_cast<uint8_t>(document.GetIntegerValue("profile", "country_id", 0));
    settings->telephonePrefix = document.GetStringValue("proof", "telephone_prefix", "");
    settings->telephoneNumber = document.GetStringValue("proof", "telephone_number", "");
    settings->telephoneExtension = document.GetStringValue("proof", "telephone_extension", "");
    settings->postalCode = document.GetStringValue("proof", "postal_code", "");
    settings->cardHolder = document.GetStringValue("proof", "card_holder", "");
    settings->cardNumber = document.GetStringValue("proof", "card_number", "");
    settings->wrongPostalCode = document.GetStringValue("proof", "wrong_postal_code", "");
    settings->wrongCardNumber = document.GetStringValue("proof", "wrong_card_number", "");
    settings->stage = document.GetStringValue("run", "stage", STAGE_ALL);
    settings->recoveredGamertag = document.GetStringValue("run", "recovered_gamertag", "");
    settings->wrongRegistrationKey = document.GetStringValue("registration", "wrong_key", "0000-0000-0000");
    settings->invalidEmail = document.GetStringValue("registration", "invalid_email", "not an address");
    settings->serviceHost = document.GetStringValue("service", "host", "");
    settings->servicePort = static_cast<uint16_t>(std::clamp<int64_t>(document.GetIntegerValue("service", "port", 80), 1, 65535));
    settings->registrationRequestPath = document.GetStringValue("service", "registration_request_path", "");
    settings->recoveryKeyRequestPath = document.GetStringValue("service", "recovery_key_request_path", "");
    settings->consoleRegistrationPath = document.GetStringValue("service", "console_registration_path", "");
    settings->publicKeyFile = document.GetStringValue("service", "public_key_file", "");
    int64_t accountsPerKey = document.GetIntegerValue("registration", "accounts_per_key", 3);
    settings->accountsPerKey = static_cast<unsigned>(std::clamp<int64_t>(accountsPerKey, 1, static_cast<int64_t>(live::MAX_STORED_USERS)));
    settings->gamertagPattern = settings->gamertag;
    settings->codes.registrationTaken = ReadCode(document, "registration_taken", 0x80154022);
    settings->codes.emailMissing = ReadCode(document, "email_missing", 0x80154014);
    settings->codes.gamertagNotAllowed = ReadCode(document, "gamertag_not_allowed", 0x80154011);
    settings->codes.wrongRegistrationKey = ReadCode(document, "wrong_registration_key", 0x80154020);
    settings->codes.usedRegistrationKey = ReadCode(document, "used_registration_key", 0x80154021);
    settings->codes.gamertagTaken = ReadCode(document, "gamertag_taken", 0x80154012);
    settings->codes.recoveryKeySent = ReadCode(document, "recovery_key_sent", 0x80154030);
    settings->codes.wrongProof = ReadCode(document, "wrong_proof", 0);
    bool knownStage = false;
    for (const char *stage : {STAGE_ALL, STAGE_CREATE, STAGE_RECOVER, STAGE_REQUEST, STAGE_COMPLETE, STAGE_REQUEST_RECOVERY, STAGE_UNREGISTERED,
                              STAGE_REGISTER_CREATE, STAGE_RECOVER_CHAIN_REQUEST, STAGE_RECOVER_CHAIN}) {
        knownStage = knownStage || settings->stage == stage;
    }
    Check(knownStage, "the settings name a stage of the run", "\"%s\"", settings->stage.c_str());
    if (!knownStage)
        return false;
    // A stage that goes on with an earlier run's gamertag takes it as that run made it.
    bool goesOn = settings->stage == STAGE_RECOVER || settings->stage == STAGE_REQUEST_RECOVERY || settings->stage == STAGE_RECOVER_CHAIN_REQUEST ||
                  settings->stage == STAGE_RECOVER_CHAIN;
    if (goesOn && !settings->recoveredGamertag.empty())
        settings->gamertag = settings->recoveredGamertag;
    size_t star = settings->gamertag.find('*');
    if (star != std::string::npos) {
        char digits[8];
        long long ticks = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        settings->clockDigits = static_cast<unsigned>(ticks % 100000);
        std::snprintf(digits, sizeof(digits), "%05u", settings->clockDigits);
        settings->gamertag.replace(star, 1, digits);
    }
    Check(!settings->gamertag.empty() && settings->gamertag.size() < live::GAMERTAG_BYTES, "the settings name a gamertag of 1 to 15 bytes", "\"%s\"",
          settings->gamertag.c_str());
    return !settings->gamertag.empty() && settings->gamertag.size() < live::GAMERTAG_BYTES;
}

// True for a stage that uses the service's sealed registration interface.
bool UsesRegistrationInterface(const Settings &settings)
{
    return settings.stage == STAGE_UNREGISTERED || settings.stage == STAGE_REGISTER_CREATE || settings.stage == STAGE_RECOVER_CHAIN_REQUEST ||
           settings.stage == STAGE_RECOVER_CHAIN;
}

// Reads the service's public key from its file beside the XBE. False when the settings name no interface or the file
// cannot be read.
bool LoadServiceKey(Settings *settings)
{
    bool named = !settings->serviceHost.empty() && !settings->consoleRegistrationPath.empty() && !settings->publicKeyFile.empty();
    Check(named, "the settings name the service's registration interface", "a host of %u bytes, port %u, key file \"%s\"",
          static_cast<unsigned>(settings->serviceHost.size()), static_cast<unsigned>(settings->servicePort), settings->publicKeyFile.c_str());
    if (!named)
        return false;
    std::string path = std::string("D:\\") + settings->publicKeyFile;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file != nullptr) {
        char block[512];
        size_t read = 0;
        while ((read = std::fread(block, 1, sizeof(block), file)) > 0)
            settings->publicKey.append(block, read);
        std::fclose(file);
    }
    Check(!settings->publicKey.empty(), "the service's public key is read", "%s: %u bytes", path.c_str(),
          static_cast<unsigned>(settings->publicKey.size()));
    return !settings->publicKey.empty();
}

// --- Frames and requests

// How often Live is stepped: a title steps it once a frame.
constexpr std::chrono::milliseconds FRAME{16};
// How long a sign-in may take before the test gives up on it: the sign-in's own limit and a margin.
constexpr std::chrono::seconds SIGN_IN_LIMIT{100};
// How long a profile request may take: its sign-in's 90 seconds, the request's 180 and a margin.
constexpr std::chrono::seconds REQUEST_LIMIT{290};
// How soon a request of a console the service does not know must end: well before its sign-in's 90 seconds.
constexpr std::chrono::seconds UNKNOWN_CONSOLE_LIMIT{30};

// The pass code the created profile gets; the recovered one gets none.
constexpr std::array<live::PasscodeInput, live::PASSCODE_INPUTS> CREATED_PASSCODE = {live::PasscodeInput::X, live::PasscodeInput::Y,
                                                                                      live::PasscodeInput::DPAD_UP, live::PasscodeInput::LEFT_TRIGGER};

const char *DescribeState(live::SignInState state)
{
    switch (state) {
    case live::SignInState::SIGNED_OUT:
        return "signed out";
    case live::SignInState::SIGNING_IN:
        return "signing in";
    case live::SignInState::SIGNED_IN:
        return "signed in";
    case live::SignInState::FAILED:
        return "failed";
    }
    return "unknown";
}

// Steps Live for a while.
void RunFrames(std::chrono::milliseconds duration)
{
    auto end = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < end) {
        live::Update();
        std::this_thread::sleep_for(FRAME);
    }
}

// How a profile request ended.
struct RequestEnd {
    live::Result result = live::Result::FAILED;
    uint32_t serviceCode = 0;
    int events = 0;                     // PROFILE_REQUEST_DONE events it left
    bool reachedGateway = false;        // its sign-in was established and its request sent the service's gateway datagrams
    std::chrono::milliseconds taken{0};
};

// Steps Live until the profile request that was started has ended; what is its name for the log.
RequestEnd FinishRequest(const char *what)
{
    RequestEnd end;
    auto start = std::chrono::steady_clock::now();
    while (live::GetProfileRequestResult() == live::Result::RUNNING && std::chrono::steady_clock::now() - start < REQUEST_LIMIT) {
        live::Update();
        // A sign-in of the console alone sends its gateway nothing: datagrams to it are the request's.
        if (live::GetDiagnostics().gatewayDatagramsSent > 0)
            end.reachedGateway = true;
        std::this_thread::sleep_for(FRAME);
    }
    end.taken = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    end.result = live::GetProfileRequestResult();
    end.serviceCode = live::GetProfileServiceCode();
    live::Event event;
    while (live::NextEvent(&event)) {
        if (event.kind == live::EventKind::PROFILE_REQUEST_DONE && event.result == end.result)
            end.events++;
    }
    Info("%s: \"%s\" after %lld ms, service code %lld (0x%08X), %d event%s", what, live::DescribeResult(end.result),
         static_cast<long long>(end.taken.count()), static_cast<long long>(static_cast<int32_t>(end.serviceCode)), static_cast<unsigned>(end.serviceCode),
         end.events, end.events == 1 ? "" : "s");
    return end;
}

// How long a request to the registration interface may take: its own 20 seconds and a margin.
constexpr std::chrono::seconds REGISTRATION_LIMIT{30};

// How a request to the registration interface ended.
struct RegistrationEnd {
    live::Result result = live::Result::FAILED;
    uint32_t status = 0;  // the reply's HTTP status
    int events = 0;       // REGISTRATION_REQUEST_DONE events it left
};

// Steps Live until the registration request that was started has ended; what is its name for the log.
RegistrationEnd FinishRegistration(const char *what)
{
    RegistrationEnd end;
    auto start = std::chrono::steady_clock::now();
    while (live::GetRegistrationRequestResult() == live::Result::RUNNING && std::chrono::steady_clock::now() - start < REGISTRATION_LIMIT) {
        live::Update();
        std::this_thread::sleep_for(FRAME);
    }
    long long taken = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    // A request that outlived its own limit and the margin is ended, so that the next one can start.
    if (live::GetRegistrationRequestResult() == live::Result::RUNNING)
        live::CancelRegistrationRequest();
    end.result = live::GetRegistrationRequestResult();
    end.status = live::GetRegistrationRequestStatus();
    live::Event event;
    while (live::NextEvent(&event)) {
        if (event.kind == live::EventKind::REGISTRATION_REQUEST_DONE && event.result == end.result)
            end.events++;
    }
    Info("%s: \"%s\" after %lld ms, status %u, %d event%s", what, live::DescribeResult(end.result), taken, static_cast<unsigned>(end.status), end.events,
         end.events == 1 ? "" : "s");
    return end;
}

// Checks that a registration request ended with this result and one event; check names the check.
void CheckRegistration(const RegistrationEnd &end, live::Result expected, const char *check)
{
    Check(end.result == expected && end.events == 1, check, "\"%s\", status %u, %d events, expected \"%s\"", live::DescribeResult(end.result),
          static_cast<unsigned>(end.status), end.events, live::DescribeResult(expected));
}

// True for a request the service refused with a failure code of its own.
bool IsRefused(const RequestEnd &end)
{
    return end.result == live::Result::SERVICE_FAILED && static_cast<int32_t>(end.serviceCode) < 0;
}

// Checks that the service refused a request with this code; check names the check.
void CheckRefusal(const RequestEnd &end, uint32_t expected, const char *check)
{
    Check(end.result == live::Result::SERVICE_FAILED && end.serviceCode == expected, check, "\"%s\", service code 0x%08X, expected 0x%08X",
          live::DescribeResult(end.result), static_cast<unsigned>(end.serviceCode), static_cast<unsigned>(expected));
}

// How many profiles the console holds.
size_t CountStoredUsers()
{
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    return live::GetStoredUsers(stored);
}

// Checks that the last request stored no profile and that the console holds as many as before; check names the check.
void CheckNothingStored(size_t before, const char *check)
{
    live::StoredUser none{};
    bool hasProfile = live::GetNewProfile(&none);
    size_t after = CountStoredUsers();
    Check(!hasProfile && after == before, check, "%u profiles before, %u after", static_cast<unsigned>(before), static_cast<unsigned>(after));
}

// The stored user with this gamertag, when the console holds one.
std::optional<live::StoredUser> FindStoredUser(const std::string &gamertag)
{
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    for (size_t index = 0; index < count; index++) {
        if (gamertag == stored[index].gamertag.data())
            return stored[index];
    }
    return std::nullopt;
}

// With a DNS server named by the build, starts the network with the console's settings and that server. False when
// that fails.
bool StartNetwork()
{
    if (LIVE_PROFILES_DNS[0] == '\0') {
        Info("the service's names are asked of the console's own DNS servers");
        return true;
    }
    status::Begin("the network");
    std::optional<network::Ipv4Address> server = network::ParseAddress(LIVE_PROFILES_DNS);
    Check(server.has_value(), "the build's DNS server is an address", "%s", LIVE_PROFILES_DNS);
    if (!server.has_value())
        return false;
    network::Ipv4Settings settings{};
    settings.mode = network::AddressMode::CONSOLE_SETTINGS;
    settings.primaryDns = *server;
    network::InitializeResult started = network::Initialize(&settings);
    Check(started == network::InitializeResult::SUCCESS, "the network starts with that DNS server", "%s", network::DescribeInitializeResult(started));
    return started == network::InitializeResult::SUCCESS;
}

// --- The checks

// What a creation asks for: the gamertag with the proof a recovery gives later.
live::NewProfile MakeNewProfile(const Settings &settings, const std::string &gamertag)
{
    live::NewProfile profile;
    profile.gamertag = gamertag;
    profile.passcode = CREATED_PASSCODE;
    profile.voucher = settings.voucher;
    profile.email = settings.email;
    profile.countryId = settings.countryId;
    profile.telephonePrefix = settings.telephonePrefix;
    profile.telephoneNumber = settings.telephoneNumber;
    profile.telephoneExtension = settings.telephoneExtension;
    profile.postalCode = settings.postalCode;
    profile.cardHolder = settings.cardHolder;
    profile.cardNumber = settings.cardNumber;
    return profile;
}

// What a recovery proves itself with: the settings' proof, for this gamertag, with this postal code and this card
// number.
live::ProfileRecovery MakeRecovery(const Settings &settings, const std::string &gamertag, const std::string &postalCode,
                                   const std::string &cardNumber)
{
    live::ProfileRecovery recovery;
    recovery.gamertag = gamertag;
    recovery.telephonePrefix = settings.telephonePrefix;
    recovery.telephoneNumber = settings.telephoneNumber;
    recovery.telephoneExtension = settings.telephoneExtension;
    recovery.postalCode = postalCode;
    recovery.cardHolder = settings.cardHolder;
    recovery.cardNumber = cardNumber;
    return recovery;
}

// The sign-in of the console alone and the gamertag check on it. False when the accounts service was not reached.
bool TestGamertagCheck(const Settings &settings)
{
    status::Begin("the gamertag check");
    live::Result started = live::StartCheckGamertag(settings.gamertag, settings.countryId);
    Check(started == live::Result::SUCCESS, "a gamertag check starts", "\"%s\": %s", settings.gamertag.c_str(), live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return false;
    Check(live::GetProfileRequestResult() == live::Result::RUNNING && live::GetSignInState() == live::SignInState::SIGNED_OUT,
          "it is under way and signs no user in", "\"%s\", %s", live::DescribeResult(live::GetProfileRequestResult()),
          DescribeState(live::GetSignInState()));
    live::Result second = live::StartCreateProfile(MakeNewProfile(settings, settings.gamertag));
    Check(second == live::Result::BUSY, "a second request meanwhile is refused", "%s", live::DescribeResult(second));
    RequestEnd end = FinishRequest("the gamertag check");
    Check(end.reachedGateway, "the sign-in of the console alone is established and its request reaches the gateway", "%u datagrams to the gateway",
          static_cast<unsigned>(live::GetDiagnostics().gatewayDatagramsSent));
    bool answered = end.result == live::Result::SUCCESS || end.result == live::Result::SERVICE_FAILED;
    Check(answered, "the accounts service answers the gamertag check", "\"%s\", service code %lld", live::DescribeResult(end.result),
          static_cast<long long>(static_cast<int32_t>(end.serviceCode)));
    Check(end.events == 1, "the request ends with one event", "%d", end.events);
    std::array<live::GamertagName, live::MAX_GAMERTAG_NAMES> names{};
    size_t count = live::GetGamertagNames(names);
    for (size_t index = 0; index < count && index < names.size(); index++)
        Info("the service named \"%s\"", names[index].data());
    Info("the service named %u gamertags", static_cast<unsigned>(count));
    return answered;
}

// The creation: the profile is stored, listed and verified, and signs in. The created user, or none.
std::optional<live::StoredUser> TestCreation(const Settings &settings)
{
    status::Begin("the creation");
    Check(!FindStoredUser(settings.gamertag).has_value(), "the console does not hold the gamertag yet", "\"%s\"", settings.gamertag.c_str());
    live::Result started = live::StartCreateProfile(MakeNewProfile(settings, settings.gamertag));
    Check(started == live::Result::SUCCESS, "a creation starts", "%s", live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return std::nullopt;
    RequestEnd end = FinishRequest("the creation");
    Check(end.result == live::Result::SUCCESS && end.events == 1, "the service creates the account and the console stores it",
          "\"%s\", service code %lld, %d events", live::DescribeResult(end.result), static_cast<long long>(static_cast<int32_t>(end.serviceCode)), end.events);
    live::StoredUser created{};
    bool hasProfile = live::GetNewProfile(&created);
    Check(hasProfile && settings.gamertag == created.gamertag.data() && created.id != 0 && created.requiresPasscode,
          "the new profile has the gamertag as typed, an id and its pass code", "\"%s\", id %016llX", created.gamertag.data(),
          static_cast<unsigned long long>(created.id));
    if (!hasProfile)
        return std::nullopt;
    std::optional<live::StoredUser> listed = FindStoredUser(settings.gamertag);
    Check(listed.has_value() && listed->id == created.id, "it is listed among the stored users", "%s", listed.has_value() ? "listed" : "not listed");
    live::StoredUserDetails details{};
    live::Result read = live::GetStoredUserDetails(created.id, &details);
    Check(read == live::Result::SUCCESS && details.domain[0] != '\0' && details.realm[0] != '\0',
          "its record verifies and has the domain and the realm the service gave", "%s: slot %u, domain \"%s\", realm \"%s\"",
          live::DescribeResult(read), static_cast<unsigned>(details.slot), details.domain.data(), details.realm.data());
    Check(live::CheckPasscode(created.id, CREATED_PASSCODE), "its pass code is the one the creation was given", "four inputs");
    return created;
}

// A sign-in of the stored user with its pass code, or without one; signs out again. what names it for the log.
void TestSignIn(const live::StoredUser &user, bool withPasscode, const char *what)
{
    status::Begin("%s", what);
    live::SignInOptions options;
    options.players[0].user = user.id;
    if (withPasscode)
        options.players[0].passcode = CREATED_PASSCODE;
    options.matchmaking = false;
    live::Result started = live::StartSignIn(options);
    Check(started == live::Result::SUCCESS, "the profile's sign-in starts", "%s: %s", what, live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    auto start = std::chrono::steady_clock::now();
    live::SignInState state = live::GetSignInState();
    while (state == live::SignInState::SIGNING_IN && std::chrono::steady_clock::now() - start < SIGN_IN_LIMIT) {
        state = live::Update();
        std::this_thread::sleep_for(FRAME);
    }
    live::SignedInUser signedIn = live::GetUser(0);
    Check(state == live::SignInState::SIGNED_IN && signedIn.id == user.id, "the profile signs in", "%s: %s, \"%s\", service code 0x%08X, user code 0x%08X",
          what, DescribeState(state), live::DescribeResult(live::GetSignInResult()), static_cast<unsigned>(live::GetServiceCode()),
          static_cast<unsigned>(signedIn.serviceCode));
    live::SignOut();
    RunFrames(std::chrono::milliseconds(500));
    live::Event event;
    while (live::NextEvent(&event)) {
        // The sign-in's events are not this test's subject.
    }
}

// The refusals: the gamertag that exists now, and a gamertag the service does not take.
void TestRefusedCreations(const Settings &settings)
{
    status::Begin("refused creations");
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t before = live::GetStoredUsers(stored);
    live::Result started = live::StartCreateProfile(MakeNewProfile(settings, settings.gamertag));
    Check(started == live::Result::SUCCESS, "a creation of the same gamertag starts", "%s", live::DescribeResult(started));
    if (started == live::Result::SUCCESS) {
        RequestEnd end = FinishRequest("the creation of the same gamertag");
        Check(IsRefused(end), "the service refuses a gamertag that exists with a failure code", "\"%s\", service code %lld (0x%08X)",
              live::DescribeResult(end.result), static_cast<long long>(static_cast<int32_t>(end.serviceCode)), static_cast<unsigned>(end.serviceCode));
        live::StoredUser none{};
        Check(!live::GetNewProfile(&none), "a refused creation stores no profile", "id %016llX", static_cast<unsigned long long>(none.id));
    }
    if (settings.refusedGamertag.empty()) {
        Info("the settings name no gamertag the service refuses: that check is skipped");
    } else {
        started = live::StartCreateProfile(MakeNewProfile(settings, settings.refusedGamertag));
        Check(started == live::Result::SUCCESS, "a creation of a gamertag the stored format allows starts", "\"%s\": %s",
              settings.refusedGamertag.c_str(), live::DescribeResult(started));
        if (started == live::Result::SUCCESS) {
            RequestEnd end = FinishRequest("the creation of a gamertag the service does not take");
            Check(IsRefused(end), "the service refuses it with a failure code", "\"%s\", service code %lld (0x%08X)", live::DescribeResult(end.result),
                  static_cast<long long>(static_cast<int32_t>(end.serviceCode)), static_cast<unsigned>(end.serviceCode));
        }
    }
    size_t after = live::GetStoredUsers(stored);
    Check(after == before, "the stored users are as they were", "%u before, %u after", static_cast<unsigned>(before), static_cast<unsigned>(after));
}

// The registration's request: a creation without a gamertag and without a key, with an e-mail address, which the
// service takes as a request and answers with its code for that, and one with an address that is none. Neither
// stores a profile.
void TestRegistrationRequest(const Settings &settings)
{
    status::Begin("the registration's request");
    size_t before = CountStoredUsers();
    live::NewProfile profile = MakeNewProfile(settings, settings.gamertag);
    profile.gamertag = {};
    profile.voucher = {};
    live::Result started = live::StartCreateProfile(profile);
    Check(started == live::Result::SUCCESS, "a creation without a gamertag and without a key starts", "%s", live::DescribeResult(started));
    if (started == live::Result::SUCCESS) {
        RequestEnd end = FinishRequest("the registration's request");
        Check(end.reachedGateway, "the sign-in of the console alone is established and its request reaches the gateway", "%u datagrams to the gateway",
              static_cast<unsigned>(live::GetDiagnostics().gatewayDatagramsSent));
        CheckRefusal(end, settings.codes.registrationTaken, "the service takes the registration's request and answers with its code for that");
        CheckNothingStored(before, "the request stores no profile");
    }
    profile.email = settings.invalidEmail;
    started = live::StartCreateProfile(profile);
    Check(started == live::Result::SUCCESS, "a request with an e-mail address that is none starts", "%s", live::DescribeResult(started));
    if (started == live::Result::SUCCESS) {
        RequestEnd end = FinishRequest("the request with an e-mail address that is none");
        CheckRefusal(end, settings.codes.emailMissing, "the service refuses a request without a valid e-mail address");
        CheckNothingStored(before, "it stores no profile");
    }
}

// A creation with the registration's key of a gamertag the service does not take: refused, and nothing is stored.
// The creations after it show that the refusal spent nothing of the key.
void TestRefusedCompletion(const Settings &settings)
{
    if (settings.refusedGamertag.empty()) {
        Info("the settings name no gamertag the service refuses: that check is skipped");
        return;
    }
    status::Begin("a refused gamertag with the key");
    size_t before = CountStoredUsers();
    live::Result started = live::StartCreateProfile(MakeNewProfile(settings, settings.refusedGamertag));
    Check(started == live::Result::SUCCESS, "a creation with the key of a gamertag the stored format allows starts", "\"%s\": %s",
          settings.refusedGamertag.c_str(), live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    RequestEnd end = FinishRequest("the creation with the key of a gamertag the service does not take");
    CheckRefusal(end, settings.codes.gamertagNotAllowed, "the service refuses a gamertag it does not take");
    CheckNothingStored(before, "it stores no profile");
}

// A creation of one more gamertag than the key makes accounts: refused as a key whose uses are spent, and nothing is
// stored.
void TestSpentRegistrationKey(const Settings &settings)
{
    status::Begin("a spent registration key");
    size_t before = CountStoredUsers();
    std::string gamertag = MakeGamertag(settings, settings.accountsPerKey);
    live::Result started = live::StartCreateProfile(MakeNewProfile(settings, gamertag));
    Check(started == live::Result::SUCCESS, "a creation of one gamertag more than the key makes starts", "\"%s\": %s", gamertag.c_str(),
          live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    RequestEnd end = FinishRequest("the creation of one gamertag more than the key makes");
    CheckRefusal(end, settings.codes.usedRegistrationKey, "the service refuses a key whose uses are spent");
    CheckNothingStored(before, "it stores no profile");
}

// A creation with a registration key the service did not issue: refused, and nothing is stored.
void TestWrongRegistrationKey(const Settings &settings)
{
    status::Begin("a wrong registration key");
    size_t before = CountStoredUsers();
    live::NewProfile profile = MakeNewProfile(settings, settings.gamertag);
    profile.voucher = settings.wrongRegistrationKey;
    live::Result started = live::StartCreateProfile(profile);
    Check(started == live::Result::SUCCESS, "a creation with a wrong registration key starts", "%s", live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    RequestEnd end = FinishRequest("the creation with a wrong registration key");
    CheckRefusal(end, settings.codes.wrongRegistrationKey, "the service refuses a wrong registration key");
    CheckNothingStored(before, "it stores no profile");
}

// A second creation of the first gamertag with the key that made it: the service refuses it as a spent key or as a
// gamertag that exists, and the console's profiles stay as they are.
void TestUsedRegistrationKey(const Settings &settings)
{
    status::Begin("a used registration key");
    size_t before = CountStoredUsers();
    live::Result started = live::StartCreateProfile(MakeNewProfile(settings, settings.gamertag));
    Check(started == live::Result::SUCCESS, "a second creation of the first gamertag with the key starts", "%s", live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    RequestEnd end = FinishRequest("the second creation of the first gamertag");
    bool used = end.serviceCode == settings.codes.usedRegistrationKey;
    bool taken = end.serviceCode == settings.codes.gamertagTaken;
    Check(end.result == live::Result::SERVICE_FAILED && (used || taken), "the service refuses a key that made an account already",
          "\"%s\", service code 0x%08X: %s", live::DescribeResult(end.result), static_cast<unsigned>(end.serviceCode),
          used ? "the key is spent" : taken ? "the gamertag is taken" : "neither of the two codes expected");
    CheckNothingStored(before, "it stores no profile");
}

// A recovery without a proof, which the service answers with its code for a key it sent: the stored profile stays.
void TestRecoveryRequest(const Settings &settings, const live::StoredUser &kept)
{
    status::Begin("the request for a recovery's key");
    size_t before = CountStoredUsers();
    live::Result started = live::StartRecoverProfile(MakeRecovery(settings, settings.gamertag, settings.postalCode, ""));
    Check(started == live::Result::SUCCESS, "a recovery without a proof starts", "%s", live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    RequestEnd end = FinishRequest("the recovery without a proof");
    CheckRefusal(end, settings.codes.recoveryKeySent, "the service answers a recovery without a proof with its code for a key it sent");
    CheckNothingStored(before, "it stores no profile");
    Check(live::CheckPasscode(kept.id, CREATED_PASSCODE), "the stored profile is as it was", "its pass code still checks");
}

// The recoveries: one of a gamertag the service does not know and one with a wrong proof, which the service refuses,
// and one with the right proof, which replaces the profile in its slot.
void TestRecovery(const Settings &settings, const live::StoredUser &created)
{
    status::Begin("the recovery");
    live::StoredUserDetails before{};
    static_cast<void>(live::GetStoredUserDetails(created.id, &before));

    // A gamertag the service does not know, made of the console's clock.
    char unknown[live::GAMERTAG_BYTES];
    long long ticks = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::snprintf(unknown, sizeof(unknown), "NoSuch%07u", static_cast<unsigned>(ticks % 10000000));
    live::Result started = live::StartRecoverProfile(MakeRecovery(settings, unknown, settings.postalCode, settings.cardNumber));
    Check(started == live::Result::SUCCESS, "a recovery of an unknown gamertag starts", "\"%s\": %s", unknown, live::DescribeResult(started));
    if (started == live::Result::SUCCESS) {
        RequestEnd end = FinishRequest("the recovery of an unknown gamertag");
        Check(IsRefused(end), "the service refuses a recovery of an unknown gamertag with a failure code", "\"%s\", service code %lld (0x%08X)",
              live::DescribeResult(end.result), static_cast<long long>(static_cast<int32_t>(end.serviceCode)), static_cast<unsigned>(end.serviceCode));
        Check(!FindStoredUser(unknown).has_value(), "it stores no profile", "\"%s\"", unknown);
    }

    // The wrong proof is a wrong postal code when the settings name one, else a wrong card number: the settings' own,
    // or one no service issues.
    bool wrongPostalCode = !settings.wrongPostalCode.empty();
    std::string wrongCardNumber = settings.wrongCardNumber.empty() ? std::string(WRONG_CARD_NUMBER) : settings.wrongCardNumber;
    started = live::StartRecoverProfile(MakeRecovery(settings, settings.gamertag, wrongPostalCode ? settings.wrongPostalCode : settings.postalCode,
                                                     wrongPostalCode ? settings.cardNumber : wrongCardNumber));
    Check(started == live::Result::SUCCESS, "a recovery with a wrong proof starts", "%s", live::DescribeResult(started));
    if (started == live::Result::SUCCESS) {
        RequestEnd end = FinishRequest("the recovery with a wrong proof");
        Check(IsRefused(end), "the service refuses a recovery with a wrong proof with a failure code", "\"%s\", service code %lld (0x%08X)",
              live::DescribeResult(end.result), static_cast<long long>(static_cast<int32_t>(end.serviceCode)), static_cast<unsigned>(end.serviceCode));
        if (settings.codes.wrongProof != 0)
            CheckRefusal(end, settings.codes.wrongProof, "its code is the one the settings expect for a wrong proof");
        Check(live::CheckPasscode(created.id, CREATED_PASSCODE), "the stored profile is as it was", "its pass code still checks");
    }
    started = live::StartRecoverProfile(MakeRecovery(settings, settings.gamertag, settings.postalCode, settings.cardNumber));
    Check(started == live::Result::SUCCESS, "a recovery with the right proof starts", "%s", live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    RequestEnd end = FinishRequest("the recovery with the right proof");
    Check(end.result == live::Result::SUCCESS && end.events == 1, "the service recovers the account and the console stores it",
          "\"%s\", service code %lld, %d events", live::DescribeResult(end.result), static_cast<long long>(static_cast<int32_t>(end.serviceCode)), end.events);
    live::StoredUser recovered{};
    bool hasProfile = live::GetNewProfile(&recovered);
    live::StoredUserDetails after{};
    live::Result read = live::GetStoredUserDetails(created.id, &after);
    Check(hasProfile && recovered.id == created.id && !recovered.requiresPasscode, "the recovered profile is the same user, without a pass code",
          "id %016llX", static_cast<unsigned long long>(recovered.id));
    Check(read == live::Result::SUCCESS && after.slot == before.slot, "it replaces the profile in its slot", "%s: slot %u, was %u",
          live::DescribeResult(read), static_cast<unsigned>(after.slot), static_cast<unsigned>(before.slot));
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    size_t held = 0;
    for (size_t index = 0; index < count; index++)
        held += stored[index].id == created.id ? 1 : 0;
    Check(held == 1, "the console holds the user once", "%u times", static_cast<unsigned>(held));
    if (hasProfile)
        TestSignIn(recovered, false, "the recovered profile's sign-in");
}

void TestRemoval(const Settings &settings, const live::StoredUser &created)
{
    status::Begin("the removal");
    live::Result deleted = live::DeleteStoredUser(created.id);
    Check(deleted == live::Result::SUCCESS, "the profile is deleted from the console", "%s", live::DescribeResult(deleted));
    live::StoredUserDetails details{};
    Check(!FindStoredUser(settings.gamertag).has_value() && live::GetStoredUserDetails(created.id, &details) == live::Result::NO_ACCOUNT,
          "it is neither listed nor found", "\"%s\"", settings.gamertag.c_str());
    Info("the account \"%s\" lives on at the service", settings.gamertag.c_str());
}

// The creations with the registration's key: a wrong key and a gamertag the service does not take are refused, the
// key then makes its accounts, each stored, verified and signing in, and is refused for one more and for the first
// gamertag again. The first profile stays on the console; the others are removed from it.
void TestCompletion(const Settings &settings)
{
    // Every account the key makes is stored before the others are removed again.
    size_t held = CountStoredUsers();
    Check(held + settings.accountsPerKey <= live::MAX_STORED_USERS, "the console has a free slot for each account the key makes",
          "%u taken, %u wanted, %u in all", static_cast<unsigned>(held), settings.accountsPerKey, static_cast<unsigned>(live::MAX_STORED_USERS));
    if (held + settings.accountsPerKey > live::MAX_STORED_USERS)
        return;
    TestWrongRegistrationKey(settings);
    TestRefusedCompletion(settings);
    std::array<std::optional<live::StoredUser>, live::MAX_STORED_USERS> created;
    unsigned accounts = settings.accountsPerKey;
    for (unsigned number = 0; number < accounts; number++) {
        Settings account = settings;
        account.gamertag = MakeGamertag(settings, number);
        created[number] = TestCreation(account);
        if (!created[number].has_value())
            return;
        TestSignIn(*created[number], true, "the new profile's sign-in");
    }
    TestSpentRegistrationKey(settings);
    TestUsedRegistrationKey(settings);
    for (unsigned number = 1; number < accounts; number++) {
        Settings account = settings;
        account.gamertag = MakeGamertag(settings, number);
        TestRemoval(account, *created[number]);
    }
    Info("the profile \"%s\" is kept on the console for the recovery's runs", settings.gamertag.c_str());
}

// --- The checks of the sealed registration interface

// Where a registration request goes: the settings' service and this path.
live::RegistrationService MakeService(const Settings &settings, const std::string &path)
{
    live::RegistrationService service;
    service.host = settings.serviceHost;
    service.port = settings.servicePort;
    service.path = path;
    service.publicKey = std::as_bytes(std::span<const char>(settings.publicKey.data(), settings.publicKey.size()));
    return service;
}

// Registers the console with this registration key, or without a proof, and checks how the request ends; what names
// it for the log.
void TestConsoleRegistration(const Settings &settings, const std::string &registrationKey, live::Result expected, const char *what)
{
    live::ConsoleRegistration registration;
    registration.service = MakeService(settings, settings.consoleRegistrationPath);
    registration.registrationKey = registrationKey;
    live::Result started = live::StartConsoleRegistration(registration);
    Check(started == live::Result::SUCCESS, "the console's registration starts", "%s: %s", what, live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    CheckRegistration(FinishRegistration(what), expected, what);
}

// A console the service does not know: its sign-in of the console alone ends CONSOLE_NOT_REGISTERED, soon, and the
// request it was for with it. The time and what the sign-in counted are printed for the log.
void TestUnknownConsole(const Settings &settings)
{
    status::Begin("a console the service does not know");
    live::Result started = live::StartCheckGamertag(settings.gamertag, settings.countryId);
    Check(started == live::Result::SUCCESS, "a gamertag check starts", "\"%s\": %s", settings.gamertag.c_str(), live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    RequestEnd end = FinishRequest("the gamertag check of a console the service does not know");
    live::Diagnostics diagnostics = live::GetDiagnostics();
    Info("the sign-in sent the ticket servers %u datagrams and the gateway %u; ticket server error %d, service code 0x%08X, detail code 0x%08X",
         static_cast<unsigned>(diagnostics.ticketDatagramsSent), static_cast<unsigned>(diagnostics.gatewayDatagramsSent),
         static_cast<int>(diagnostics.ticketServerError), static_cast<unsigned>(diagnostics.serviceCode), static_cast<unsigned>(diagnostics.detailCode));
    Info("%u errors of the ticket servers were not acted on, the last with code %d", static_cast<unsigned>(diagnostics.ignoredTicketServerErrors),
         static_cast<int>(diagnostics.ignoredTicketServerErrorCode));
    Check(end.result == live::Result::CONSOLE_NOT_REGISTERED, "the request ends: the service does not know the console", "\"%s\" after %lld ms",
          live::DescribeResult(end.result), static_cast<long long>(end.taken.count()));
    Check(end.taken < UNKNOWN_CONSOLE_LIMIT, "it ends soon, not at the sign-in's time limit", "%lld ms, at most %lld",
          static_cast<long long>(end.taken.count()), static_cast<long long>(std::chrono::milliseconds(UNKNOWN_CONSOLE_LIMIT).count()));
}

// What a console the service does not know is told and may ask: no account, no registration without a key or with a
// made-up one, and a registration request, which is refused for an address that is none and taken for one that is.
void TestUnregistered(const Settings &settings)
{
    TestUnknownConsole(settings);
    status::Begin("registrations the service refuses");
    TestConsoleRegistration(settings, "", live::Result::KEY_REFUSED, "the service refuses a console's registration without a proof");
    TestConsoleRegistration(settings, settings.wrongRegistrationKey, live::Result::KEY_REFUSED,
                            "the service refuses a console's registration with a made-up key");
    status::Begin("the registration's request");
    live::RegistrationRequest request;
    request.service = MakeService(settings, settings.registrationRequestPath);
    request.email = settings.invalidEmail;
    live::Result started = live::StartRegistrationRequest(request);
    Check(started == live::Result::SUCCESS, "a registration request with an e-mail address that is none starts", "%s", live::DescribeResult(started));
    if (started == live::Result::SUCCESS) {
        CheckRegistration(FinishRegistration("the registration request with an address that is none"), live::Result::FIELD_REFUSED,
                          "the service refuses the address");
    }
    request.email = settings.email;
    started = live::StartRegistrationRequest(request);
    Check(started == live::Result::SUCCESS, "a registration request with an e-mail address starts", "%s", live::DescribeResult(started));
    if (started == live::Result::SUCCESS)
        CheckRegistration(FinishRegistration("the registration request"), live::Result::SUCCESS, "the service records the registration request");
}

// The request for a recovery's key with the profile off the console: the kept profile is deleted, and the service
// takes the request for its gamertag.
void TestRecoveryKeyRequest(const Settings &settings)
{
    status::Begin("the request for a recovery's key");
    std::optional<live::StoredUser> kept = FindStoredUser(settings.gamertag);
    Check(kept.has_value(), "the console holds the profile an earlier run kept", "\"%s\"", settings.gamertag.c_str());
    if (kept.has_value())
        TestRemoval(settings, *kept);
    live::RecoveryKeyRequest request;
    request.service = MakeService(settings, settings.recoveryKeyRequestPath);
    request.gamertag = settings.gamertag;
    live::Result started = live::StartRecoveryKeyRequest(request);
    Check(started == live::Result::SUCCESS, "a request for the recovery's key starts", "\"%s\": %s", settings.gamertag.c_str(),
          live::DescribeResult(started));
    if (started == live::Result::SUCCESS)
        CheckRegistration(FinishRegistration("the request for the recovery's key"), live::Result::SUCCESS, "the service takes the request");
}

// The recovery onto a console that does not hold the profile: the console, which the service knows, registers without
// a proof, and the recovery with the key the service sent stores the profile, which signs in and is removed again.
void TestRecoveryChain(const Settings &settings)
{
    status::Begin("the recovery with the key");
    Check(!FindStoredUser(settings.gamertag).has_value(), "the console does not hold the profile", "\"%s\"", settings.gamertag.c_str());
    TestConsoleRegistration(settings, "", live::Result::SUCCESS, "the service takes the registration of a console it knows without a proof");
    live::Result started = live::StartRecoverProfile(MakeRecovery(settings, settings.gamertag, settings.postalCode, settings.cardNumber));
    Check(started == live::Result::SUCCESS, "a recovery with the key starts", "%s", live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return;
    RequestEnd end = FinishRequest("the recovery with the key");
    Check(end.result == live::Result::SUCCESS && end.events == 1, "the service recovers the account and the console stores it",
          "\"%s\", service code %lld, %d events", live::DescribeResult(end.result), static_cast<long long>(static_cast<int32_t>(end.serviceCode)), end.events);
    live::StoredUser recovered{};
    bool hasProfile = live::GetNewProfile(&recovered);
    std::optional<live::StoredUser> listed = FindStoredUser(settings.gamertag);
    Check(hasProfile && listed.has_value() && listed->id == recovered.id && !recovered.requiresPasscode,
          "the recovered profile is listed under its gamertag, without a pass code", "id %016llX", static_cast<unsigned long long>(recovered.id));
    if (!hasProfile)
        return;
    live::StoredUserDetails details{};
    live::Result read = live::GetStoredUserDetails(recovered.id, &details);
    Check(read == live::Result::SUCCESS && details.domain[0] != '\0', "its record verifies and has the domain the service gave",
          "%s: slot %u, domain \"%s\", realm \"%s\"", live::DescribeResult(read), static_cast<unsigned>(details.slot), details.domain.data(),
          details.realm.data());
    TestSignIn(recovered, false, "the recovered profile's sign-in");
    TestRemoval(settings, recovered);
}

void TestProfiles()
{
    live::SetLogLevel(live::LogLevel::STATES);
    status::Begin("the settings");
    Settings settings;
    if (!LoadSettings(&settings) || !StartNetwork())
        return;
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    Check(count < live::MAX_STORED_USERS, "the console has a free account slot", "%u of %u taken", static_cast<unsigned>(count),
          static_cast<unsigned>(live::MAX_STORED_USERS));
    if (UsesRegistrationInterface(settings)) {
        if (!LoadServiceKey(&settings))
            return;
        if (settings.stage == STAGE_UNREGISTERED) {
            TestUnregistered(settings);
        } else if (settings.stage == STAGE_REGISTER_CREATE) {
            status::Begin("the console's registration");
            TestConsoleRegistration(settings, settings.voucher, live::Result::SUCCESS, "the service takes the console's registration with the key");
            TestCompletion(settings);
        } else if (settings.stage == STAGE_RECOVER_CHAIN_REQUEST) {
            TestRecoveryKeyRequest(settings);
        } else {
            TestRecoveryChain(settings);
        }
        live::Shutdown();
        return;
    }
    if (settings.stage == STAGE_RECOVER || settings.stage == STAGE_REQUEST_RECOVERY) {
        status::Begin("the kept profile");
        std::optional<live::StoredUser> kept = FindStoredUser(settings.gamertag);
        Check(kept.has_value(), "the console holds the profile an earlier run kept", "\"%s\"", settings.gamertag.c_str());
        if (!kept.has_value())
            return;
        if (settings.stage == STAGE_REQUEST_RECOVERY) {
            TestRecoveryRequest(settings, *kept);
            live::Shutdown();
            return;
        }
        TestRecovery(settings, *kept);
        TestRemoval(settings, *kept);
        live::Shutdown();
        return;
    }
    if (count == live::MAX_STORED_USERS)
        return;
    if (settings.stage == STAGE_COMPLETE) {
        TestCompletion(settings);
        live::Shutdown();
        return;
    }
    if (settings.stage == STAGE_REQUEST) {
        TestRegistrationRequest(settings);
        live::Shutdown();
        return;
    }
    if (!TestGamertagCheck(settings))
        return;
    std::optional<live::StoredUser> created = TestCreation(settings);
    if (!created.has_value())
        return;
    TestSignIn(*created, true, "the new profile's sign-in");
    TestRefusedCreations(settings);
    if (settings.stage == STAGE_CREATE) {
        Info("the profile \"%s\" is kept on the console for the recovery's run", settings.gamertag.c_str());
        live::Shutdown();
        return;
    }
    TestRecovery(settings, *created);
    TestRemoval(settings, *created);
    live::Shutdown();
}

}  // namespace

int main()
{
    status::Start("live_profiles", 0);
    TestProfiles();
    std::printf("live_profiles: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
