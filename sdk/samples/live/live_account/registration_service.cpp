// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The registration interface's settings (registration_service.hpp).

#include "registration_service.hpp"

#include <charconv>
#include <optional>
#include <span>
#include <xodk/network/network.hpp>
#include <xodk/runtime/files/ini.hpp>
#include <xodk/runtime/files/safe_save.hpp>

namespace account {

namespace ini = xodk::runtime::files::ini;
namespace live = xodk::live;
namespace network = xodk::network;
namespace safe_save = xodk::runtime::files::safe_save;

namespace {

constexpr const char *SETTINGS_PATH = "D:\\live_account.ini";
constexpr const char *SERVICE_SECTION = "service";
constexpr const char *CODES_SECTION = "codes";

// A code as the file spells it: 0x and hexadecimal digits.
std::optional<uint32_t> ParseCode(std::string_view text)
{
    if (!text.starts_with("0x"))
        return std::nullopt;
    text.remove_prefix(2);
    uint32_t code = 0;
    std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), code, 16);
    if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size())
        return std::nullopt;
    return code;
}

}  // namespace

bool LoadRegistrationSettings(RegistrationSettings *settings)
{
    ini::Document document;
    if (ini::Document::LoadFile(SETTINGS_PATH, &document) != ini::Result::SUCCESS)
        return false;
    settings->name = document.GetStringValue(SERVICE_SECTION, "name", "");
    settings->server = document.GetStringValue(SERVICE_SECTION, "server", "");
    settings->port = static_cast<uint16_t>(document.GetIntegerValue(SERVICE_SECTION, "port", 80));
    settings->registrationKeyPath = document.GetStringValue(SERVICE_SECTION, "registration_key_path", "");
    settings->recoveryKeyPath = document.GetStringValue(SERVICE_SECTION, "recovery_key_path", "");
    settings->consolePath = document.GetStringValue(SERVICE_SECTION, "console_path", "");
    settings->keyPattern = document.GetStringValue(SERVICE_SECTION, "key_pattern", "");
    settings->codes.clear();
    for (const std::string &name : document.ListKeyNames(CODES_SECTION)) {
        if (std::optional<uint32_t> code = ParseCode(name))
            settings->codes.push_back({*code, document.GetStringValue(CODES_SECTION, name, "")});
    }
    std::string keyPath = "D:\\" + document.GetStringValue(SERVICE_SECTION, "public_key", "");
    return safe_save::ReadFileContents(keyPath.c_str(), &settings->publicKey) == safe_save::Result::SUCCESS;
}

bool IsConsoleSetToService(const RegistrationSettings &settings)
{
    std::optional<network::Ipv4Address> server = network::ParseAddress(settings.server);
    return server.has_value() && network::GetAddresses().primaryDns == *server;
}

live::RegistrationService MakeRegistrationService(const RegistrationSettings &settings, std::string_view path)
{
    live::RegistrationService service;
    service.host = settings.server;
    service.port = settings.port;
    service.path = path;
    service.publicKey = std::as_bytes(std::span(settings.publicKey));
    return service;
}

}  // namespace account
