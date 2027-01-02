// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK Dash's settings-file editing and debugger line (sdk/tools/xodk_dash/extension_settings.cpp on XODK's INI
// documents, debugger_line.cpp), on the
// build machine: turning extensions on and off in oxos_extensions.ini and setting the debugger's address in oxos_gdb.ini,
// keeping every other line, comment and line ending; the DEBUGGER line under the logo from oxos_gdb's status line; and
// the title folders in xodk_dash.ini; the title list made from a made-up disk (title_list.cpp: an XBE directly in a title
// folder, the order, a title folder that cannot be listed, what may be deleted); the Xbox Live services (the
// live_service lines of xodk_dash.ini, the row the console's DNS servers are, the one row that is on); the XBOX LIVE
// tab's profiles panel (live_profiles.cpp: the split in two panels, which profiles a highlighted service lists, the
// highlight's moves, which actions the highlighted and the active service allow, what the dialogs say) and ADD's flow
// (profile_creation.cpp: the two paths' steps, the checks of what is typed, the service's codes); and OXOS's version text. Each
// check prints "xodk_dash_host: PASS name" or "xodk_dash_host: FAIL name" with the text it got; the exit status is the
// number of failures.

#include "console_registration.hpp"
#include "dash_settings.hpp"
#include "debugger_line.hpp"
#include "extension_text.hpp"
#include "extensions.hpp"
#include "extension_settings.hpp"
#include "live_friends.hpp"
#include "live_messages.hpp"
#include "live_profiles.hpp"
#include "live_registration.hpp"
#include "live_services.hpp"
#include "profile_creation.hpp"
#include "profile_recovery.hpp"
#include "title_tree.hpp"
#include "titles.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <string>
#include <vector>

namespace ini = xodk::runtime::files::ini;

namespace {

int failures = 0;

void Check(const std::string &name, const std::string &got, const std::string &wanted)
{
    if (got == wanted) {
        std::printf("xodk_dash_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("xodk_dash_host: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", name.c_str(), got.c_str(), wanted.c_str());
}

void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

// A check with what it found, which is printed when it fails.
void CheckThat(const std::string &name, bool passed, const std::string &found)
{
    Check(name, passed ? std::string("yes") : "no: " + found, "yes");
}

// oxos_extensions.ini as OXOS ships it, in its shape: a comment block, then one section per extension.
const std::string EXTENSIONS = "; OXOS kernel extensions\n"
                               "; enabled = yes loads it before each title\n"
                               "\n"
                               "[oxos_gdb]\n"
                               "extension = oxos_gdb.xos\n"
                               "enabled = no   ; the debugger\n"
                               "logging_enabled = no\n"
                               "\n"
                               "[oxos_trainers]\n"
                               "extension = oxos_trainers.xos\n"
                               "enabled = yes\n"
                               "logging_enabled = no\n";

// oxos_extensions.ini's text after turning an extension on or off, as the dash's APPLY does.
std::string SetExtensionEnabled(const std::string &text, const std::string &name, const std::string &file, bool enabled)
{
    ini::Document settings = ini::Document::ParseText(text);
    if (!dash::extension_settings::SetExtensionEnabled(&settings, name, file, enabled))
        return "error: the names do not fit";
    return settings.WriteText();
}

std::string GetValue(const std::string &text, const std::string &section, const std::string &key)
{
    return ini::Document::ParseText(text).GetStringValue(section, key, "missing");
}

void CheckExtensions()
{
    std::string on = SetExtensionEnabled(EXTENSIONS, "oxos_gdb", "oxos_gdb.xos", true);
    Check("enable keeps everything else", on,
          "; OXOS kernel extensions\n; enabled = yes loads it before each title\n\n[oxos_gdb]\nextension = oxos_gdb.xos\n"
          "enabled = yes   ; the debugger\nlogging_enabled = no\n\n[oxos_trainers]\nextension = oxos_trainers.xos\nenabled = yes\n"
          "logging_enabled = no\n");
    std::string off = SetExtensionEnabled(EXTENSIONS, "OXOS_Trainers", "oxos_trainers.xos", false);
    Check("disable by name in any case", GetValue(off, "oxos_trainers", "enabled"), "no");
    Check("disable leaves the other section", GetValue(off, "oxos_gdb", "enabled"), "no");
    Check("on and off again is the file as it was",
          SetExtensionEnabled(SetExtensionEnabled(EXTENSIONS, "oxos_trainers", "oxos_trainers.xos", false), "oxos_trainers", "oxos_trainers.xos", true),
          EXTENSIONS);

    std::string added = SetExtensionEnabled(EXTENSIONS, "my_hook", "my_hook.xos", true);
    Check("an unlisted extension gets a section at the end", added,
          EXTENSIONS + "\n[my_hook]\nextension = my_hook.xos\nenabled = yes\n");

    std::string noEnabledLine = "[oxos_gdb]\nextension = oxos_gdb.xos\n\n[other]\nextension = other.xos\n";
    Check("a section without an enabled line gets one after its settings", SetExtensionEnabled(noEnabledLine, "oxos_gdb", "oxos_gdb.xos", true),
          "[oxos_gdb]\nextension = oxos_gdb.xos\nenabled = yes\n\n[other]\nextension = other.xos\n");

    std::string windows = "[oxos_gdb]\r\nextension = oxos_gdb.xos\r\nenabled = no\r\n";
    Check("Windows line endings stay", SetExtensionEnabled(windows, "oxos_gdb", "oxos_gdb.xos", true),
          "[oxos_gdb]\r\nextension = oxos_gdb.xos\r\nenabled = yes\r\n");
    Check("new lines take the file's endings", SetExtensionEnabled(windows, "my_hook", "my_hook.xos", true),
          windows + "\r\n[my_hook]\r\nextension = my_hook.xos\r\nenabled = yes\r\n");
    Check("an unfinished last line is finished first", SetExtensionEnabled("[a]\nenabled = no", "b", "b.xos", true),
          "[a]\nenabled = no\n\n[b]\nextension = b.xos\nenabled = yes\n");
    Check("an empty file gets the section", SetExtensionEnabled("", "oxos_gdb", "oxos_gdb.xos", true),
          "[oxos_gdb]\nextension = oxos_gdb.xos\nenabled = yes\n");
    Check("a name the file cannot hold", SetExtensionEnabled("", "bad]name", "bad.xos", true), "error: the names do not fit");
}

// oxos_gdb.ini: settings with no section.
const std::string DEBUGGER = "; oxos_gdb settings\nname = oxos-gdb\nport = 2159\nstatic_ip =\nwait_for_gdb = no\n";

// oxos_gdb.ini's text after the IP ADDRESS tab sets the debugger's fixed address ("" for DHCP), as SaveDebugger does.
std::string SetStaticAddress(const std::string &text, const std::string &address)
{
    ini::Document settings = ini::Document::ParseText(text);
    if (settings.SetValue("", "static_ip", address) != ini::Result::SUCCESS)
        return "error";
    return settings.WriteText();
}

void CheckDebuggerAddress()
{
    Check("a static address", SetStaticAddress(DEBUGGER, "192.0.2.10"),
          "; oxos_gdb settings\nname = oxos-gdb\nport = 2159\nstatic_ip = 192.0.2.10\nwait_for_gdb = no\n");
    Check("back to DHCP", SetStaticAddress(SetStaticAddress(DEBUGGER, "192.0.2.10"), ""), DEBUGGER);
    Check("the value reads back", GetValue(SetStaticAddress(DEBUGGER, "192.0.2.10"), "", "static_ip"), "192.0.2.10");
    Check("a missing line goes after the last setting", SetStaticAddress("; comment\nname = kit\n", "192.0.2.10"),
          "; comment\nname = kit\nstatic_ip = 192.0.2.10\n");
    Check("an empty file gets the line", SetStaticAddress("", "192.0.2.10"), "static_ip = 192.0.2.10\n");
    Check("a section's key is not the top's", GetValue("[other]\nstatic_ip = 192.0.2.1\n", "", "static_ip"), "missing");
}

// The debugger's line for facts, as Describe writes it.
std::string Describe(const dash::debugger_line::Facts &facts)
{
    std::string line = "what the string held before";
    dash::debugger_line::Describe(facts, line);
    return line;
}

void CheckDebuggerLine()
{
    using dash::debugger_line::Facts;
    Check("not loaded", Describe(Facts{false, "oxos-gdb.local 192.0.2.10:2159", "oxos-gdb", ""}), "DEBUGGER: DISABLED");
    Check("an address", Describe(Facts{true, "oxos-gdb.local 192.0.2.10:2159", "oxos-gdb", ""}), "DEBUGGER: oxos-gdb.local / 192.0.2.10");
    Check("another port", Describe(Facts{true, "kit.local 192.0.2.10:3000", "kit", ""}), "DEBUGGER: kit.local / 192.0.2.10:3000");
    Check("no address yet", Describe(Facts{true, "oxos-gdb.local", "oxos-gdb", ""}), "DEBUGGER: oxos-gdb.local");
    Check("serial only", Describe(Facts{true, "serial", "oxos-gdb", ""}), "DEBUGGER: SERIAL");
    Check("an older kernel: the name", Describe(Facts{true, "", "kit", ""}), "DEBUGGER: kit.local");
    Check("an older kernel: the fixed address", Describe(Facts{true, "", "kit", "192.0.2.10/24 gateway 192.0.2.1"}), "DEBUGGER: kit.local / 192.0.2.10");
}

// A Transports in one line, for comparing: "ADDRESS|serial|attached OVER".
std::string Summarise(const dash::debugger_line::Transports &transports)
{
    return std::string(transports.address) + "|" + (transports.serial ? "serial" : "") + "|" + (transports.attached ? "attached " : "") +
           std::string(transports.attachedOver);
}

void CheckDebuggerTransports()
{
    using dash::debugger_line::DescribeTransports;
    using dash::debugger_line::Facts;
    namespace bits = dash::extensions;
    const std::string status = "oxos-gdb.local 192.0.2.10:2159";
    Check("network only, waiting", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK})), "192.0.2.10||");
    Check("network only, attached: LAN", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK | bits::GDB_ATTACHED})),
          "192.0.2.10||attached LAN");
    Check("serial only, attached: SERIAL", Summarise(DescribeTransports(Facts{true, "serial", "oxos-gdb", "", bits::GDB_SERIAL | bits::GDB_ATTACHED})),
          "|serial|attached SERIAL");
    uint32_t both = bits::GDB_NETWORK | bits::GDB_SERIAL | bits::GDB_ATTACHED;
    Check("both, over serial", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", both | bits::GDB_ON_SERIAL})),
          "192.0.2.10|serial|attached SERIAL");
    Check("both, over the network", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", both | bits::GDB_ON_NETWORK})),
          "192.0.2.10|serial|attached LAN");
    Check("both, a kernel that does not tell", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", both})), "192.0.2.10|serial|attached ");
    Check("another port", std::string(DescribeTransports(Facts{true, "kit.local 192.0.2.10:3000", "kit", "", bits::GDB_NETWORK}).address), "192.0.2.10:3000");
    Check("no address yet", Summarise(DescribeTransports(Facts{true, "oxos-gdb.local", "oxos-gdb", "", bits::GDB_NETWORK})), "||");
    Check("an older kernel: the fixed address", std::string(DescribeTransports(Facts{true, "", "kit", "192.0.2.10/24", 0}).address), "192.0.2.10");
    uint32_t serialHost = bits::GDB_NETWORK | bits::GDB_SERIAL | bits::GDB_SERIAL_HOST;
    Check("a PC on the serial port", DescribeTransports(Facts{true, status, "oxos-gdb", "", serialHost}).serialHost);
    Check("serial on, nobody talking", !DescribeTransports(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK | bits::GDB_SERIAL}).serialHost);
    Check("cable out: no address", std::string(DescribeTransports(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK, true}).address), "");
    Check("cable out, the line", Describe(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK, true}), "DEBUGGER: NO CABLE");
    Check("cable out, serial on, the line", Describe(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK | bits::GDB_SERIAL, true}),
          "DEBUGGER: SERIAL");
}

// A settings' folders in one line, the deploy folder marked: "E:\XODK-DEV*|F:\Games".
std::string Summarise(const dash::settings::DashSettings &settings)
{
    std::string text;
    for (size_t index = 0; index < settings.titleFolders.size(); index++)
        text += (index == 0 ? "" : "|") + settings.titleFolders[index] + (index == settings.deployIndex ? "*" : "");
    return text;
}

void CheckExtensionStatus()
{
    using namespace dash::extensions;
    using dash::extension_text::DescribeStatus;
    constexpr uint32_t RUNS = INSTALLED | LISTED | ENABLED | LOADED;
    Extension debugger{DEBUGGER_NAME, "oxos_gdb.xos", "", RUNS | GDB_NETWORK | GDB_SERIAL, 0, 0, 0xBFC05000, 128 * 1024, ""};
    Check("extension status: both transports", DescribeStatus("LOADED", debugger), "LOADED (NETWORK + SERIAL), 128 KB");
    debugger.state = RUNS | GDB_NETWORK;
    Check("extension status: the network", DescribeStatus("LOADED", debugger), "LOADED (NETWORK), 128 KB");
    debugger.state = RUNS | GDB_SERIAL | GDB_SERIAL_HOST | GDB_WAIT_FOR_GDB;
    Check("extension status: serial, waiting", DescribeStatus("LOADED", debugger), "LOADED (SERIAL), PC ON SERIAL, WAITS FOR GDB, 128 KB");
    debugger.state = RUNS | GDB_NETWORK | GDB_SERIAL | GDB_ATTACHED | GDB_ON_NETWORK;
    Check("extension status: gdb attached", DescribeStatus("LOADED", debugger), "LOADED (NETWORK + SERIAL), GDB ATTACHED OVER LAN, 128 KB");
    debugger.state = INSTALLED | LISTED;
    Check("extension status: disabled", DescribeStatus("DISABLED", debugger), "DISABLED");
    Extension other{"oxos_igs", "oxos_igs.xos", "", RUNS, 0, 0, 0xBFC00000, 20 * 1024 - 100, ""};
    Check("extension status: no transports", DescribeStatus("LOADED", other), "LOADED, 20 KB");
    other.state = RUNS | GDB_NETWORK;
    Check("extension status: another's own bits", DescribeStatus("LOADED", other), "LOADED, BITS 00040000, 20 KB");
}

void CheckTitleFolders()
{
    auto Parse = [](const char *text) {
        return dash::settings::Parse(ini::Document::ParseText(text));
    };
    Check("no file: the default", Summarise(Parse("")), "E:\\XODK-DEV*");
    Check("the first versions' dev_folder", Summarise(Parse("dev_folder = F:\\dev\r\n")), "F:\\dev*");
    Check("title folders in their numbers' order, deploys to the first",
          Summarise(Parse("title_folder2 = F:\\Games\ntitle_folder1 = E:\\XODK-DEV\n")), "E:\\XODK-DEV*|F:\\Games");
    Check("deploy_folder by name", Summarise(Parse("title_folder1 = E:\\XODK-DEV\ntitle_folder2 = F:\\Games\ndeploy_folder = title_folder2\n")),
          "E:\\XODK-DEV|F:\\Games*");
    Check("deploy_folder by path, any case", Summarise(Parse("title_folder1 = E:\\A\ntitle_folder3 = f:/games/\ndeploy_folder = F:\\GAMES\n")),
          "E:\\A|F:\\games*");
    Check("title folders win over dev_folder", Summarise(Parse("dev_folder = E:\\old\ntitle_folder1 = E:\\new ; comment\n")), "E:\\new*");
    Check("a deploy_folder naming no folder: the first", Summarise(Parse("title_folder1 = E:\\A\ndeploy_folder = title_folder9\n")), "E:\\A*");
    dash::settings::DashSettings settings = Parse("title_folder1 = E:\\A\ntitle_folder4 = F:\\B\n");
    Check("the folders' numbers", settings.titleFolderNumbers.size() == 2 && settings.titleFolderNumbers[1] == 4);
    Check("the same folder", dash::settings::IsSameFolder("f:\\Games\\", "F:\\GAMES"));
    Check("an FTP path", dash::settings::ToFtpPath("F:\\Games"), "/F/Games");
}

// OXOS's version from kernel export 445: a version text, or nothing for anything else at that address.
void CheckFtpPassiveSettings()
{
    auto Parse = [](const char *text) {
        return dash::settings::Parse(ini::Document::ParseText(text));
    };
    dash::settings::DashSettings none = Parse("title_folder1 = E:\\A\n");
    Check("no passive settings: any port, the console's address", none.ftpPassiveFirstPort == 0 && none.ftpPassiveAddress.empty());
    dash::settings::DashSettings xemu = Parse("ftp_passive_ports = 12200-12231\nftp_passive_address = 127.0.0.1\n");
    Check("a passive port range", xemu.ftpPassiveFirstPort == 12200 && xemu.ftpPassiveLastPort == 12231);
    Check("a passive address", xemu.ftpPassiveAddress, "127.0.0.1");
    Check("one port", Parse("ftp_passive_ports = 5000-5000\n").ftpPassiveLastPort == 5000);
    Check("a range the wrong way round is ignored", Parse("ftp_passive_ports = 6000-5000\n").ftpPassiveFirstPort == 0);
    Check("port 0 is ignored", Parse("ftp_passive_ports = 0-10\n").ftpPassiveFirstPort == 0);
    Check("a port past 65535 is ignored", Parse("ftp_passive_ports = 65000-70000\n").ftpPassiveFirstPort == 0);
    Check("not a range is ignored", Parse("ftp_passive_ports = 12200\n").ftpPassiveFirstPort == 0);
    Check("a name is not an address", Parse("ftp_passive_address = localhost\n").ftpPassiveAddress.empty());
    Check("a number past 255 is not an address", Parse("ftp_passive_address = 10.0.2.256\n").ftpPassiveAddress.empty());
    Check("three numbers are not an address", Parse("ftp_passive_address = 10.0.2\n").ftpPassiveAddress.empty());
}

// A service as one text: "NAME|PRIMARY|SECONDARY", "|DOMAIN" for one with a domain, "|ID VERSION REGIONS" for one with a title.
std::string Summarise(const dash::live_services::Service &service)
{
    std::string text = service.label + "|" + service.primaryDns + "|" + service.secondaryDns + (service.domain.empty() ? "" : "|" + service.domain);
    if (service.title.has_value())
        text += std::format("|{:08X} {:08X} {:08X}", service.title->id, service.title->version, service.title->regions);
    return text;
}

std::string Summarise(const std::vector<dash::live_services::Service> &services)
{
    std::string text;
    for (const dash::live_services::Service &service : services)
        text += (text.empty() ? "" : "; ") + Summarise(service);
    return text;
}

// A live_service line's value read: the service, or "error: " and why not.
std::string ReadService(const char *value)
{
    dash::live_services::Service service;
    std::string problem = dash::live_services::ParseService(value, &service);
    return problem.empty() ? Summarise(service) : "error: " + problem;
}

// The live_service lines of xodk_dash.ini: the name quoted or not, spaces, one server, bad addresses, the numbering.
void CheckLiveServiceLines()
{
    using dash::live_services::ListServices;
    Check("a quoted name", ReadService("\"My Service\",192.0.2.10,192.0.2.11"), "My Service|192.0.2.10|192.0.2.11");
    Check("a quoted name keeps brackets, dots and commas", ReadService("\"Test (a.b), east\",192.0.2.10,192.0.2.11"), "Test (a.b), east|192.0.2.10|192.0.2.11");
    Check("a quoted name keeps its spaces", ReadService("\" My  Service \",192.0.2.10,192.0.2.11"), " My  Service |192.0.2.10|192.0.2.11");
    Check("a name without quotes", ReadService("My Service,192.0.2.10,192.0.2.11"), "My Service|192.0.2.10|192.0.2.11");
    Check("spaces around the commas", ReadService("  \"My Service\" , 192.0.2.10 ,\t192.0.2.11  "), "My Service|192.0.2.10|192.0.2.11");
    Check("spaces around the commas, no quotes", ReadService(" My Service , 192.0.2.10 , 192.0.2.11 "), "My Service|192.0.2.10|192.0.2.11");
    Check("the second server left out", ReadService("\"My Service\",192.0.2.10"), "My Service|192.0.2.10|0.0.0.0");
    Check("the second server left out after a comma", ReadService("My Service,192.0.2.10,"), "My Service|192.0.2.10|0.0.0.0");
    Check("leading zeros are dropped", ReadService("My Service,192.000.002.010,001.1.1.1"), "My Service|192.0.2.10|1.1.1.1");
    Check("no address", ReadService("\"My Service\""), "error: it has no DNS server after its name");
    Check("no address, no quotes", ReadService("My Service"), "error: it has no DNS server after its name");
    Check("an empty address", ReadService("My Service,,192.0.2.11"), "error: its first DNS server is not an IPv4 address");
    Check("a name as an address", ReadService("My Service,dns.example,192.0.2.11"), "error: its first DNS server is not an IPv4 address");
    Check("a number past 255", ReadService("My Service,192.0.2.256"), "error: its first DNS server is not an IPv4 address");
    Check("three numbers", ReadService("My Service,192.0.2"), "error: its first DNS server is not an IPv4 address");
    Check("0.0.0.0 as the first server", ReadService("My Service,0.0.0.0,192.0.2.11"), "error: its first DNS server is not an IPv4 address");
    Check("a bad second server", ReadService("My Service,192.0.2.10,192.0.2."), "error: its second DNS server is not an IPv4 address");
    Check("a third server is no domain", ReadService("My Service,192.0.2.10,192.0.2.11,192.0.2.12"),
          "error: its domain is not a host name of at most 19 characters");
    Check("a domain after the servers, as written", ReadService("\"My Service\",192.0.2.10,192.0.2.11,Example-1.net"),
          "My Service|192.0.2.10|192.0.2.11|Example-1.net");
    Check("spaces around the domain", ReadService("My Service, 192.0.2.10, 192.0.2.11 , example.net "), "My Service|192.0.2.10|192.0.2.11|example.net");
    Check("a domain with the second server left out", ReadService("My Service,192.0.2.10,,example.net"), "My Service|192.0.2.10|0.0.0.0|example.net");
    Check("an empty domain is none", ReadService("My Service,192.0.2.10,192.0.2.11,"), "My Service|192.0.2.10|192.0.2.11");
    Check("a domain in the second server's place", ReadService("My Service,192.0.2.10,example.net"),
          "error: its second DNS server is not an IPv4 address");
    Check("a domain with a space", ReadService("My Service,192.0.2.10,192.0.2.11,example net"),
          "error: its domain is not a host name of at most 19 characters");
    const std::string noTitleId = "error: its title ID is not two letters and a number (XO-100) or eight hex digits";
    Check("a title after the domain", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,58550007,0x00010002,0x00000001"),
          "My Service|192.0.2.10|192.0.2.11|example.net|58550007 00010002 00000001");
    Check("a title ID whose number is past 16 bits, a version after it", ReadService("My Service,192.0.2.10,,, IN-1234567 , 3"), noTitleId);
    Check("the regions left out, the domain too", ReadService("My Service,192.0.2.10,,, XO-100 , 3"),
          "My Service|192.0.2.10|0.0.0.0|584F0064 00000003 80000007");
    Check("the version left out", ReadService("My Service,192.0.2.10,,example.net,IN-65535"),
          "My Service|192.0.2.10|0.0.0.0|example.net|494EFFFF 00000000 80000007");
    Check("an empty title is none", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,,,"), "My Service|192.0.2.10|192.0.2.11|example.net");
    Check("a title ID that is a word", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,more"), noTitleId);
    Check("a title ID past 16 bits", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,XO-65536"), noTitleId);
    Check("a title ID of seven digits", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,FFFE000"), noTitleId);
    Check("a version without a title ID", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,,3"), noTitleId);
    Check("a version that is no number", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,XO-100,-1"), "error: its title version is not a number");
    Check("a version past 32 bits", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,XO-100,0x100000000"),
          "error: its title version is not a number");
    Check("regions that are no number", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,XO-100,3,all"),
          "error: its title regions are not a number");
    Check("an eighth field", ReadService("My Service,192.0.2.10,192.0.2.11,example.net,XO-100,3,7,more"), "error: its title regions are not a number");
    Check("a domain of 19 characters", ReadService("My Service,192.0.2.10,192.0.2.11,abcdefghijklmno.net"),
          "My Service|192.0.2.10|192.0.2.11|abcdefghijklmno.net");
    Check("a domain of 20 characters", ReadService("My Service,192.0.2.10,192.0.2.11,abcdefghijklmnop.net"),
          "error: its domain is not a host name of at most 19 characters");
    Check("no name", ReadService(",192.0.2.10,192.0.2.11"), "error: it has no name");
    Check("an empty quoted name", ReadService("\"\",192.0.2.10"), "error: it has no name");
    Check("a quote that does not close", ReadService("\"My Service,192.0.2.10"), "error: its name's closing quote is missing");
    Check("text after the closing quote", ReadService("\"My\" Service,192.0.2.10"), "error: it has no DNS server after its name");

    auto Parse = [](const std::string &text) {
        return dash::settings::Parse(ini::Document::ParseText(text));
    };
    const std::vector<dash::live_services::Service> builtIn = ListServices({}, false);
    Check("of the built-in services Insignia alone has a title", builtIn.size() == 4 && !builtIn[0].title.has_value() && !builtIn[1].title.has_value() &&
                                                                     builtIn[2].title.has_value() && !builtIn[3].title.has_value());
    const std::string insigniaTitle = std::format("{:08X} {:08X} {:08X}", builtIn[2].title->id, builtIn[2].title->version, builtIn[2].title->regions);
    const std::string defaults = "Default||; XB LIVE|152.42.145.249|1.1.1.1|xb.live; Insignia|46.101.64.175|1.1.1.1|insignia.live|" + insigniaTitle + "; "
                                 "XODK Live|3.150.193.238|1.1.1.1|team-assembly.com";
    dash::settings::DashSettings none = Parse("title_folder1 = E:\\A\n");
    Check("no live_service line: Default and the built-in services", Summarise(ListServices(none.liveServices, none.liveServicesListed)), defaults);
    Check("no live_service line: nothing ignored", none.problems.empty());
    dash::settings::DashSettings shipped = Parse("live_service1 = \"XB LIVE\",152.42.145.249,1.1.1.1,xb.live\n"
                                                 "live_service2 = \"Insignia\",46.101.64.175,1.1.1.1,insignia.live\n"
                                                 "live_service3 = \"XODK Live\",3.150.193.238,1.1.1.1,team-assembly.com\n");
    dash::settings::DashSettings titled = Parse("live_service1 = Mine,192.0.2.1,,INSIGNIA.live,XK-100\n"
                                                "live_service2 = Other,192.0.2.2,,example.net\n");
    Check("a title of the file goes before the built-in one, another service gets none",
          Summarise(ListServices(titled.liveServices, titled.liveServicesListed)),
          "Default||; Mine|192.0.2.1|0.0.0.0|INSIGNIA.live|584B0064 00000000 80000007; Other|192.0.2.2|0.0.0.0|example.net");
    Check("the default file's lines from before the titles are the built-in services",
          Summarise(ListServices(shipped.liveServices, shipped.liveServicesListed)), defaults);
    dash::settings::DashSettings gaps = Parse("live_service7 = \"Seven\",192.0.2.7\nLIVE_SERVICE2 = Two, 192.0.2.2, 192.0.2.3\n"
                                              "live_service16 = Sixteen,192.0.2.16\n");
    Check("in their numbers' order, gaps allowed, after Default", Summarise(ListServices(gaps.liveServices, gaps.liveServicesListed)),
          "Default||; Two|192.0.2.2|192.0.2.3; Seven|192.0.2.7|0.0.0.0; Sixteen|192.0.2.16|0.0.0.0");
    dash::settings::DashSettings many = Parse("live_service1 = One,192.0.2.1\nlive_service17 = Seventeen,192.0.2.17\nlive_service0 = Zero,192.0.2.0\n"
                                              "live_service = None,192.0.2.20\nlive_service02 = Padded,192.0.2.2\n");
    Check("a number past 16, 0, none or padded is ignored", Summarise(many.liveServices), "One|192.0.2.1|0.0.0.0");
    Check("each ignored line is counted", many.problems.size() == 4);
    Check("an ignored line is named with the reason", many.problems.empty() ? "" : many.problems[0], "live_service17 is ignored: its number is not 1 to 16");
    dash::settings::DashSettings bad = Parse("live_service1 = \"Broken\",192.0.2\nlive_service2 = Good,192.0.2.2\n");
    Check("a bad line is ignored, the others stay", Summarise(bad.liveServices), "Good|192.0.2.2|0.0.0.0");
    Check("a bad line's reason", bad.problems.size() == 1 ? bad.problems[0] : "", "live_service1 is ignored: its first DNS server is not an IPv4 address");
    dash::settings::DashSettings onlyBad = Parse("live_service1 = Broken\n");
    Check("a file whose only line is bad lists Default alone", Summarise(ListServices(onlyBad.liveServices, onlyBad.liveServicesListed)), "Default||");
    dash::settings::DashSettings twice = Parse("live_service1 = Same,192.0.2.1\nlive_service2 = Same,192.0.2.2\n");
    Check("two services may have one name", Summarise(twice.liveServices), "Same|192.0.2.1|0.0.0.0; Same|192.0.2.2|0.0.0.0");
    Check("the title folders are read beside them", Parse("title_folder1 = E:\\A\nlive_service1 = One,192.0.2.1\n").titleFolders[0], "E:\\A");
}

// A DNS setting as one text: "auto", or "PRIMARY, SECONDARY".
std::string Summarise(const dash::live_services::DnsSetting &setting)
{
    return setting.manual ? setting.primaryDns + ", " + setting.secondaryDns : "auto";
}

// The row the console's DNS servers are, and the rule that one row is on.
void CheckLiveServiceChoice()
{
    using namespace dash::live_services;
    const std::vector<Service> services = ListServices({Service{"One", "192.0.2.1", "192.0.2.9", ""}, Service{"Two", "192.0.2.2", "0.0.0.0", ""}}, true);
    const DnsSetting automatic{false, "192.0.2.1", "192.0.2.9"};
    const DnsSetting one{true, "192.0.2.1", "192.0.2.9"};
    const DnsSetting two{true, "192.0.2.2", "0.0.0.0"};
    const DnsSetting custom{true, "192.0.2.1", "192.0.2.8"};
    Check("the network's own servers: Default", FindService(services, automatic, false) == 0);
    Check("a service's servers set by hand: its row", FindService(services, one, false) == 1 && FindService(services, two, false) == 2);
    Check("another second server: no row", FindService(services, custom, false) == -1);
    Check("the servers the other way round: no row", FindService(services, DnsSetting{true, "192.0.2.9", "192.0.2.1"}, false) == -1);
    Check("servers set by hand to nothing: no row, not Default", FindService(services, DnsSetting{true, "0.0.0.0", "0.0.0.0"}, false) == -1);
    Check("two rows with the same servers: the first", FindService(ListServices({services[1], services[1]}, true), one, false) == 1);
    Check("ON takes the row's servers", Summarise(PickService(services, automatic, false, 2, true)), "192.0.2.2, 0.0.0.0");
    Check("ON on another row turns the first off", FindService(services, PickService(services, one, false, 2, true), false) == 2);
    Check("ON on Default: the network's own servers", Summarise(PickService(services, two, false, 0, true)), "auto");
    Check("ON from servers that are no row's", Summarise(PickService(services, custom, false, 1, true)), "192.0.2.1, 192.0.2.9");
    Check("ON on the row that is on changes nothing", PickService(services, one, false, 1, true) == one);
    Check("OFF on the row that is on goes back to Default", Summarise(PickService(services, two, false, 2, false)), "auto");
    Check("OFF on a row that is off changes nothing", PickService(services, one, false, 2, false) == one);
    Check("OFF on Default changes nothing", PickService(services, automatic, false, 0, false) == automatic);
    Check("OFF with no row on changes nothing", PickService(services, custom, false, 1, false) == custom);
    Check("a row past the list changes nothing", PickService(services, one, false, 3, true) == one && PickService(services, one, false, -1, true) == one);
    Check("a first DNS server's service", FindServiceName(services, "192.0.2.2"), "Two");
    Check("with leading zeros, as IP ADDRESS shows it", FindServiceName(services, "192.000.002.001"), "One");
    Check("a service's second DNS server is not its name's", FindServiceName(services, "192.0.2.9"), "");
    Check("an address that is no service's", FindServiceName(services, "192.0.2.3"), "");
    Check("no address has no name, not Default's", FindServiceName(services, "") + FindServiceName(services, "0.0.0.0"), "");
    Check("two services with one first server: the first's name",
          FindServiceName(ListServices({Service{"First", "192.0.2.1", "0.0.0.0", ""}, services[1]}, true), "192.0.2.1"), "First");
    Check("the network's servers to a service's: another service", IsServiceChange(automatic, one));
    Check("a service's servers to the network's: another service", IsServiceChange(two, automatic));
    Check("one service's servers to another's: another service", IsServiceChange(one, two));
    Check("another second server: another service", IsServiceChange(one, custom));
    Check("the same servers applied again: the same service", !IsServiceChange(one, DnsSetting{true, "192.0.2.1", "192.0.2.9"}));
    Check("the network's servers both times, whatever is kept for later: the same service",
          !IsServiceChange(automatic, DnsSetting{false, "192.0.2.2", "0.0.0.0"}));
    // With a fixed address the network gives no DNS servers: Default cannot be chosen and is never the row that is on.
    Check("Default can be chosen with DHCP, not with a fixed address", CanChoose(services[0], false) && !CanChoose(services[0], true));
    Check("a service can be chosen with either", CanChoose(services[1], false) && CanChoose(services[1], true));
    Check("a fixed address without DNS servers set by hand: no row", FindService(services, automatic, true) == -1);
    Check("a fixed address with a service's servers: its row", FindService(services, two, true) == 2);
    Check("ON on Default with a fixed address changes nothing", PickService(services, two, true, 0, true) == two);
    Check("OFF on the row that is on, with a fixed address, changes nothing", PickService(services, two, true, 2, false) == two);
    Check("ON on a service with a fixed address takes its servers", Summarise(PickService(services, automatic, true, 1, true)), "192.0.2.1, 192.0.2.9");
    Check("Default with a fixed address says why it cannot be chosen", DescribeReason(services[0], true), "NEEDS DHCP");
    Check("Default on DHCP says nothing", DescribeReason(services[0], false), "");
    Check("a service's row says nothing: no address is shown", DescribeReason(services[1], true).empty() && DescribeReason(services[2], false).empty());
    Check("the custom servers' line names no address", std::string(CUSTOM_LINE), "CUSTOM DNS SERVERS");
    Check("a service's details", DescribeDetails(Service{"Example Live", "192.0.2.1", "192.0.2.9", "example.net"}, true),
          "NAME  Example Live\nDNS 1  192.0.2.1\nDNS 2  192.0.2.9\nDOMAIN  example.net\nACTIVE");
    Check("a service with one server and no domain", DescribeDetails(services[2], false),
          "NAME  Two\nDNS 1  192.0.2.2\nDNS 2  NONE\nDOMAIN  NONE\nNOT ACTIVE");
    Check("Default's details: fixed words and the original service's domain", DescribeDetails(services[0], true),
          "NAME  Default\nDNS 1  DEFAULT\nDNS 2  DEFAULT\nDOMAIN  xbox.com\nACTIVE");
    Check("Default's details while not active", DescribeDetails(services[0], false),
          "NAME  Default\nDNS 1  DEFAULT\nDNS 2  DEFAULT\nDOMAIN  xbox.com\nNOT ACTIVE");
}

void CheckOxosVersion()
{
    using dash::debugger_line::ReadOxosVersion;
    Check("an OXOS release", ReadOxosVersion("0.6.6"), "0.6.6");
    Check("a serial build", ReadOxosVersion("0.6.6-S"), "0.6.6-S");
    Check("a local build", ReadOxosVersion("DEV-S"), "DEV-S");
    Check("no export", ReadOxosVersion(nullptr), "");
    const char code[] = {'\x55', '\x89', '\xe5', '\x83', '\xec', '\x08', '\0'};
    Check("a function's code", ReadOxosVersion(code), "");
    Check("printable but not a version", ReadOxosVersion("U\x89\xe5"), "");
    Check("empty", ReadOxosVersion(""), "");
    char unended[40];
    for (char &character : unended)
        character = '1';
    Check("no NUL within 32 bytes", ReadOxosVersion(unended), "");
}

// A made-up disk: each folder that exists with its entries, and how often each was listed and measured.
struct TestDisk {
    std::map<std::string, std::vector<dash::titles::FolderEntry>> folders;
    std::map<std::string, std::string> certificateNames;  // by XBE path
    std::map<std::string, uint32_t> titleIds;             // by XBE path
    std::map<std::string, uint8_t> pictures;              // by XBE path: the value of its picture's blue channel
    bool readsPictures = true;                            // false: a disk without the call
    std::vector<std::string> listed;
    std::vector<std::string> measured;
    std::vector<std::string> pictureReads;
    std::vector<std::string> certificateReads;

    dash::titles::Disk Open()
    {
        dash::titles::Disk disk;
        disk.listFolder = [this](const std::string &folder, std::vector<dash::titles::FolderEntry> *entries) {
            listed.push_back(folder);
            entries->clear();
            auto found = folders.find(folder);
            if (found == folders.end())
                return false;
            *entries = found->second;
            return true;
        };
        disk.readCertificate = [this](const std::string &xbe) {
            certificateReads.push_back(xbe);
            dash::titles::Certificate certificate;
            if (auto found = certificateNames.find(xbe); found != certificateNames.end())
                certificate.name = found->second;
            if (auto found = titleIds.find(xbe); found != titleIds.end())
                certificate.titleId = found->second;
            return certificate;
        };
        disk.measureFolder = [this](const std::string &folder) {
            measured.push_back(folder);
            return uint64_t{5000};
        };
        if (readsPictures) {
            disk.readPicture = [this](const std::string &xbe, dash::titles::TitlePicture *picture) {
                pictureReads.push_back(xbe);
                auto found = pictures.find(xbe);
                if (found == pictures.end())
                    return false;
                picture->width = 128;
                picture->height = 128;
                picture->pixels.assign(128 * 128, 0xFF000000 | found->second);
                return true;
            };
        }
        return disk;
    }
};

dash::titles::FolderEntry File(const char *name, uint64_t size = 100)
{
    return dash::titles::FolderEntry{name, false, size, 1'700'000'000};
}

dash::titles::FolderEntry Folder(const char *name)
{
    return dash::titles::FolderEntry{name, true, 0, 0};
}

// A list as text: each listed folder's entries in the list's order (a title as its path with its name, size and kind, a
// plain folder as "subfolder" and its path, an entry not read yet as "unread"), then the folders read.
std::string Summarise(const dash::titles::TitleList &list)
{
    std::string text;
    for (const dash::titles::ListedFolder &folder : list.listedFolders) {
        for (const dash::titles::ListedEntry &entry : folder.entries) {
            if (entry.state != dash::titles::ReadState::READ)
                text += "unread " + dash::titles::JoinPath(folder.path, entry.name) + "\n";
            else if (entry.titleCount == 0)
                text += "subfolder " + dash::titles::JoinPath(folder.path, entry.name) + "\n";
            for (int index = entry.firstTitle; index >= 0 && index < entry.firstTitle + entry.titleCount; index++) {
                const dash::titles::InstalledTitle &title = list.titles[static_cast<size_t>(index)];
                text += title.path + " [" + title.name + "] " + std::to_string(title.bytes) + (title.ownsFolder ? " folder " + title.folder : " file") +
                        " in " + title.parent + "\n";
            }
        }
    }
    for (const dash::titles::ListedFolder &folder : list.listedFolders)
        text += std::string(folder.available ? "read " : "unavailable ") + folder.path + "\n";
    return text;
}

std::string Join(const std::vector<std::string> &items)
{
    std::string text;
    for (const std::string &item : items)
        text += (text.empty() ? "" : "|") + item;
    return text;
}

// A drive's top folder as a title folder ("C:", as the settings keep it): its folders come first, titles' and plain ones
// together by name in any case, then its own XBEs, which are titles; its files that are not XBEs are nothing; its
// folders without an XBE are plain folders; nothing below the folders directly in it is read; and no folder is
// measured outside the deploy folder.
void CheckDriveTitleFolder()
{
    using namespace dash::titles;
    TestDisk disk;
    disk.folders["C:"] = {File("xboxdash.xbe", 1'900'000), File("Zeta.XBE", 300), File("notes.txt"), File("alpha.xbe", 200), Folder("tools"),
                          Folder("Apps"), Folder("fonts")};
    disk.folders["C:\\tools"] = {File("default.xbe"), File("second.xbe"), Folder("data")};
    disk.folders["C:\\Apps"] = {Folder("One")};
    disk.folders["C:\\Apps\\One"] = {File("default.xbe")};
    disk.folders["C:\\fonts"] = {File("font.bin")};
    disk.certificateNames["C:\\xboxdash.xbe"] = "Dashboard";
    disk.certificateNames["C:\\tools\\default.xbe"] = "Tools";
    TitleList list;
    ListFolder(disk.Open(), "C:", "C:", false, &list);
    Check("a drive's top folder: its folders by name, whatever is in them, then its own XBEs", Summarise(list),
          "subfolder C:\\Apps\nsubfolder C:\\fonts\n"
          "C:\\tools\\default.xbe [Tools] 0 folder tools in C:\n"
          "C:\\tools\\second.xbe [tools] 0 folder tools in C:\n"
          "C:\\alpha.xbe [alpha.xbe] 200 file in C:\n"
          "C:\\xboxdash.xbe [Dashboard] 1900000 file in C:\n"
          "C:\\Zeta.XBE [Zeta.XBE] 300 file in C:\n"
          "read C:\n");
    Check("only the folder and the folders directly in it are read", Join(disk.listed), "C:|C:\\Apps|C:\\fonts|C:\\tools");
    Check("nothing is measured outside the deploy folder", Join(disk.measured), "");
    Check("an XBE without a folder has none to name", GetOwnFolder(list.titles[2]), "");
    Check("a title's own folder", GetOwnFolder(list.titles[0]), "C:\\tools");
}

// A picture scaled down for a row: each texel the average, in linear light, of the square it covers; a picture that is
// small enough, or whose sides are no powers of two, stays as it is.
void CheckPictureScaling()
{
    using namespace dash::titles;
    // 4 x 4 texels: the top left square of four one colour, the top right two white and two black, the bottom left
    // half transparent, the bottom right black.
    TitlePicture picture;
    picture.width = 4;
    picture.height = 4;
    picture.pixels = {0xFF204080, 0xFF204080, 0xFFFFFFFF, 0xFF000000,
                      0xFF204080, 0xFF204080, 0xFF000000, 0xFFFFFFFF,
                      0xFF0000FF, 0xFF0000FF, 0xFF000000, 0xFF000000,
                      0x000000FF, 0x000000FF, 0xFF000000, 0xFF000000};
    ScaleDownPicture(&picture, 2);
    Check("a 4 x 4 picture scales down to 2 x 2", picture.width == 2 && picture.height == 2 && picture.pixels.size() == 4);
    if (picture.pixels.size() != 4)
        return;
    char pixels[64];
    std::snprintf(pixels, sizeof(pixels), "%08X %08X %08X %08X", static_cast<unsigned>(picture.pixels[0]), static_cast<unsigned>(picture.pixels[1]),
                  static_cast<unsigned>(picture.pixels[2]), static_cast<unsigned>(picture.pixels[3]));
    // Half white and half black is half the light: 255 * 0.5 ^ (1 / 2.2) = 186, not the 128 an average of the values gives.
    Check("each texel is the average of its square, in linear light", pixels, "FF204080 FFBABABA 800000FF FF000000");
    TitlePicture title;
    title.width = 128;
    title.height = 128;
    title.pixels.assign(128 * 128, 0xFF336699);
    ScaleDownPicture(&title, 32);
    bool uniform = title.width == 32 && title.height == 32 && title.pixels.size() == 32 * 32;
    for (uint32_t pixel : title.pixels)
        uniform = uniform && pixel == 0xFF336699;
    Check("a 128 x 128 picture of one colour is 32 x 32 of that colour", uniform);
    TitlePicture wide;
    wide.width = 8;
    wide.height = 2;
    wide.pixels.assign(16, 0xFF102030);
    ScaleDownPicture(&wide, 2);
    Check("a picture that is wider than tall is scaled along its width alone", wide.width == 2 && wide.height == 2 && wide.pixels.size() == 4
                                                                                   && wide.pixels[3] == 0xFF102030);
    TitlePicture small;
    small.width = 16;
    small.height = 16;
    small.pixels.assign(256, 0xFF010203);
    ScaleDownPicture(&small, 32);
    Check("a picture smaller than the side stays as it is", small.width == 16 && small.height == 16 && small.pixels.size() == 256);
    TitlePicture odd;
    odd.width = 6;
    odd.height = 6;
    odd.pixels.assign(36, 0xFF010203);
    ScaleDownPicture(&odd, 2);
    Check("a picture whose sides are no powers of two stays as it is", odd.width == 6 && odd.pixels.size() == 36);
}

// The XBE that stands for a title's folder: its default.xbe in any case, else its only XBE; none among several.
void CheckFolderXbe()
{
    using namespace dash::titles;
    TestDisk disk;
    disk.folders["E:\\Games"] = {Folder("Kart"), Folder("Port"), Folder("Solo"), Folder("Upper"), File("loose.xbe")};
    disk.folders["E:\\Games\\Kart"] = {File("tool.xbe"), File("default.xbe"), File("aaa.xbe")};
    disk.folders["E:\\Games\\Port"] = {File("test_one.xbe"), File("test_two.xbe")};
    disk.folders["E:\\Games\\Solo"] = {File("game.xbe"), File("readme.txt")};
    disk.folders["E:\\Games\\Upper"] = {File("DEFAULT.XBE"), File("other.xbe")};
    TitleList list;
    ListFolder(disk.Open(), "E:\\Games", "E:\\Games", false, &list);
    // The list: Kart's aaa, default, tool (0 to 2), Port's two (3, 4), Solo's game (5), Upper's DEFAULT, other (6, 7), loose (8).
    Check("the folders' XBEs are listed folder by folder", list.titles.size() == 9 && list.titles[1].file == "default.xbe" && list.titles[5].file == "game.xbe"
                                                               && list.titles[6].file == "DEFAULT.XBE");
    if (list.titles.size() != 9)
        return;
    Check("a folder's default.xbe stands for it, wherever it sorts", FindFolderXbe(list, 0, 3) == 1);
    Check("a folder of several XBEs without a default.xbe has none", FindFolderXbe(list, 3, 5) == -1);
    Check("a folder's only XBE stands for it", FindFolderXbe(list, 5, 6) == 5);
    Check("default.xbe in capitals is the same file", FindFolderXbe(list, 6, 8) == 6);
    Check("a range past the list has none", FindFolderXbe(list, 9, 10) == -1);
}

// --- The title list read a piece at a time

constexpr int BIG_FOLDER_TITLES = 850;

// The name of the big folder's title number (1 to BIG_FOLDER_TITLES): "Title 0007".
std::string BigTitleName(int number)
{
    char name[32];
    std::snprintf(name, sizeof(name), "Title %04d", number);
    return name;
}

// A disk whose title folder E:\Big holds BIG_FOLDER_TITLES titles' folders (each a default.xbe with a certificate and
// a picture; those whose number divides by 10 carry no picture), one plain folder with a title's folder in it, and two
// XBEs of its own. Every read of it is counted, as a slow disk's would be waited for.
void MakeBigDisk(TestDisk *disk)
{
    std::vector<dash::titles::FolderEntry> entries;
    // Out of order, as a disk lists them.
    for (int number = BIG_FOLDER_TITLES; number >= 1; number--) {
        std::string name = BigTitleName(number);
        entries.push_back(Folder(name.c_str()));
        std::string folder = "E:\\Big\\" + name;
        disk->folders[folder] = {File("default.xbe"), File("readme.txt")};
        disk->certificateNames[folder + "\\default.xbe"] = "Game " + std::to_string(number);
        disk->titleIds[folder + "\\default.xbe"] = 0x58580000u + static_cast<uint32_t>(number);
        if (number % 10 != 0)
            disk->pictures[folder + "\\default.xbe"] = static_cast<uint8_t>(number & 0xFF);
    }
    entries.push_back(File("zz_loose.xbe", 300));
    entries.push_back(Folder("plain"));
    entries.push_back(File("AA_loose.xbe", 200));
    entries.push_back(File("notes.txt"));
    disk->folders["E:\\Big"] = entries;
    disk->folders["E:\\Big\\plain"] = {Folder("Inner")};
    disk->folders["E:\\Big\\plain\\Inner"] = {File("default.xbe")};
}

// How many disk reads a made-up disk has answered.
size_t CountReads(const TestDisk &disk)
{
    return disk.listed.size() + disk.certificateReads.size() + disk.pictureReads.size() + disk.measured.size();
}

// The nodes' keys, one a line: the rows' order.
std::string JoinKeys(const std::vector<dash::screen::TitleNode> &nodes)
{
    std::string text;
    for (const dash::screen::TitleNode &node : nodes)
        text += node.key + "\n";
    return text;
}

// The index of the node whose label is label, or -1.
int FindNode(const std::vector<dash::screen::TitleNode> &nodes, const std::string &label)
{
    for (size_t index = 0; index < nodes.size(); index++) {
        if (nodes[index].label == label)
            return static_cast<int>(index);
    }
    return -1;
}

// Chooses and carries out jobs until count were done or none is left; the entries' names of the DETAILS jobs, in the
// order they were chosen, go to chosen when it is given. A picture's result is only counted.
int RunJobs(TestDisk &disk, dash::titles::TitleList *list, const dash::titles::Focus &focus, int count, std::vector<std::string> *chosen = nullptr)
{
    dash::titles::Disk opened = disk.Open();
    dash::titles::TitlePicture picture;
    int done = 0;
    while (done < count) {
        std::optional<dash::titles::Job> job = dash::titles::ChooseJob(list, focus);
        if (!job)
            break;
        if (chosen != nullptr && job->kind == dash::titles::JobKind::DETAILS)
            chosen->push_back(job->entry.name);
        dash::titles::ApplyResult(list, dash::titles::RunJob(opened, *job), &picture);
        done++;
    }
    return done;
}

// A folder of 850 titles: every row is there after the one listing; the rows around the selection are read first, then
// the pages ahead in the direction the selection moves, then the rest from the top; no row moves as details arrive; a
// row opened before it is read is read next and has a loading row until then; and beginning the list again drops what
// was asked before.
void CheckTitleScan()
{
    using namespace dash::titles;
    using namespace dash::screen;
    TestDisk disk;
    MakeBigDisk(&disk);
    TitleList list;
    BeginList(&list, {TitleFolder{"E:\\Big", false}}, 32);
    OpenFolders open{TitleNodeKey("E:\\Big")};
    std::vector<TitleNode> nodes = ListTitleNodes(list, open);
    Check("before anything is read: the title folder's row and a loading row under it",
          nodes.size() == 2 && nodes[0].kind == TitleNodeKind::TITLE_FOLDER && nodes[0].loading && nodes[1].kind == TitleNodeKind::LOADING
              && nodes[1].label == "LOADING...");
    Check("nothing was read from the disk to show them", CountReads(disk) == 0);
    Check("the list is not complete", !IsComplete(list));

    // The first job is the folder's names: one listing, and every row is there.
    Focus focus;
    Check("the first job lists the folder's names", RunJobs(disk, &list, focus, 1) == 1 && Join(disk.listed) == "E:\\Big" && CountReads(disk) == 1);
    nodes = ListTitleNodes(list, open);
    size_t rows = 1 + BIG_FOLDER_TITLES + 1 + 2;
    CheckThat("after the one listing every folder and XBE is a row", nodes.size() == rows, std::to_string(nodes.size()));
    if (nodes.size() != rows)
        return;
    bool unread = true;
    for (size_t index = 1; index < nodes.size(); index++)
        unread = unread && nodes[index].unread && nodes[index].title == -1;
    Check("every row is unread, a folder a plain folder until it is read",
          unread && nodes[1].kind == TitleNodeKind::SUBFOLDER && nodes[1].label == "plain" && nodes[2].label == "Title 0001"
              && nodes[850].label == "Title 0849");
    Check("the folders are in one run by name, a plain one among the titles', then the XBEs by name",
          nodes[851].label == "Title 0850" && nodes[852].label == "AA_loose.xbe" && nodes[852].kind == TitleNodeKind::XBE
              && nodes[853].label == "zz_loose.xbe");
    Check("the title folder's row says it is still read", nodes[0].loading && nodes[0].count == 2 && nodes[0].hasFolders);
    const std::string order = JoinKeys(nodes);

    // The selection on Title 0400, moving down: its row first, then its neighbours by distance, then the pages below.
    size_t selected = static_cast<size_t>(FindNode(nodes, "Title 0400"));
    std::vector<int> wanted;
    FindFocus(nodes, selected, 1, &focus, &wanted);
    CheckThat("the rows near the selection are a page each way", focus.near.size() == 2 * FOCUS_PAGE_ROWS + 1 && focus.ahead.size() == 2 * FOCUS_PAGE_ROWS,
          std::to_string(focus.near.size()) + " " + std::to_string(focus.ahead.size()));
    Check("no picture is wanted while no row is read", wanted.empty());
    std::vector<std::string> chosen;
    RunJobs(disk, &list, focus, 5, &chosen);
    Check("the selected row is read first, then its neighbours by distance", Join(chosen),
          "Title 0400|Title 0401|Title 0399|Title 0402|Title 0398");
    RunJobs(disk, &list, focus, 2 * FOCUS_PAGE_ROWS - 4, &chosen);
    CheckThat("a page each way is read before anything else", chosen.size() == 2 * FOCUS_PAGE_ROWS + 1 && chosen.back() == "Title 0384", chosen.back());
    chosen.clear();
    RunJobs(disk, &list, focus, 3, &chosen);
    Check("then the rows ahead, in the direction the selection moves", Join(chosen), "Title 0417|Title 0418|Title 0419");
    RunJobs(disk, &list, focus, 2 * FOCUS_PAGE_ROWS - 3, &chosen);
    chosen.clear();
    RunJobs(disk, &list, focus, 2, &chosen);
    Check("then the rest, from the top", Join(chosen), "plain|Title 0001");
    // Moving up reads ahead above.
    selected = static_cast<size_t>(FindNode(nodes, "Title 0700"));
    FindFocus(nodes, selected, -1, &focus, &wanted);
    chosen.clear();
    RunJobs(disk, &list, focus, 2 * FOCUS_PAGE_ROWS + 3, &chosen);
    CheckThat("a selection that moves up is read ahead above it",
          chosen.size() == 2 * FOCUS_PAGE_ROWS + 3 && chosen[0] == "Title 0700" && chosen[2 * FOCUS_PAGE_ROWS + 1] == "Title 0683"
              && chosen[2 * FOCUS_PAGE_ROWS + 2] == "Title 0682",
          Join(chosen));
    CheckThat("each entry was read once: one listing of its folder and one certificate", disk.certificateReads.size() == disk.listed.size() - 2,
          std::to_string(disk.certificateReads.size()) + " " + std::to_string(disk.listed.size()));

    // The rows as they are now: none moved, the read ones are titles' folders, the others still plain.
    std::vector<TitleNode> later = ListTitleNodes(list, open);
    Check("no row moved as details arrived", JoinKeys(later) == order);
    int read = FindNode(later, "Title 0400");
    int waiting = FindNode(later, "Title 0200");
    const TitleNode &readRow = later[static_cast<size_t>(read)];
    const TitleNode &waitingRow = later[static_cast<size_t>(waiting)];
    Check("a row that was read is its title's folder", readRow.kind == TitleNodeKind::FOLDER && !readRow.unread && readRow.title >= 0 && readRow.count == 1);
    Check("its picture is its only XBE's", readRow.picture == readRow.title);
    Check("a row not read yet is still a plain folder", waitingRow.kind == TitleNodeKind::SUBFOLDER && waitingRow.unread);
    Check("the plain folder that was read stays one", later[1].kind == TitleNodeKind::SUBFOLDER && !later[1].unread);
    // A kept row is made again from the list alone when its details arrive.
    TitleNode kept = nodes[static_cast<size_t>(read)];
    RefreshTitleNode(list, open, &kept);
    Check("a kept row made again is the row a new list of rows has", kept.kind == TitleNodeKind::FOLDER && kept.key == later[static_cast<size_t>(read)].key
                                                                         && kept.title == later[static_cast<size_t>(read)].title && !kept.unread);
    TitleNode heading = nodes[0];
    RefreshTitleNode(list, open, &heading);
    CheckThat("the title folder's row counts the titles read so far", heading.loading && heading.count == later[0].count && heading.count > 60,
          std::to_string(heading.count));

    // A on a row that is not read yet: it is open at once with a loading row under it, and read before the rows near
    // the selection.
    std::string early = TitleNodeKey("E:\\Big", "E:\\Big\\Title 0200");
    open.insert(early);
    later = ListTitleNodes(list, open);
    waiting = FindNode(later, "Title 0200");
    Check("an unread row that is opened has a loading row under it",
          later.size() == rows + 1 && later[static_cast<size_t>(waiting)].open && later[static_cast<size_t>(waiting) + 1].kind == TitleNodeKind::LOADING
              && later[static_cast<size_t>(waiting) + 1].depth == 2);
    FindFocus(later, static_cast<size_t>(FindNode(later, "Title 0600")), 1, &focus, &wanted);
    focus.urgent = later[static_cast<size_t>(waiting)].entry;
    chosen.clear();
    RunJobs(disk, &list, focus, 2, &chosen);
    Check("it is read before the rows near the selection", Join(chosen), "Title 0200|Title 0600");
    later = ListTitleNodes(list, open);
    Check("read, it shows its XBE in the loading row's place", later.size() == rows + 1 && later[static_cast<size_t>(waiting) + 1].kind == TitleNodeKind::XBE
                                                                   && later[static_cast<size_t>(waiting) + 1].label == "default.xbe");
    // The plain folder opened: its names are a job of their own, with a loading row until they are read.
    open.insert(TitleNodeKey("E:\\Big", "E:\\Big\\plain"));
    later = ListTitleNodes(list, open);
    Check("an open plain folder that is not listed yet has a loading row", later[2].kind == TitleNodeKind::LOADING);
    int inside = AddListedFolder(&list, "E:\\Big\\plain", "E:\\Big", false);
    Check("the plain folder is listed once", inside == 1 && AddListedFolder(&list, "E:\\Big\\plain", "E:\\Big", false) == 1);
    chosen.clear();
    RunJobs(disk, &list, Focus{}, 1, &chosen);
    later = ListTitleNodes(list, open);
    Check("its names are read before any more details, and what it holds is a row at once", chosen.empty() && later[2].label == "Inner" && later[2].depth == 2
                                                                                               && later[2].unread);
    FindFocus(later, 2, 1, &focus, &wanted);
    focus.urgent = EntryRef{};
    RunJobs(disk, &list, focus, 1, &chosen);
    later = ListTitleNodes(list, open);
    Check("selected, that row is read next", Join(chosen) == "Inner" && later[2].kind == TitleNodeKind::FOLDER && later[2].location == "E:\\Big");

    // Everything read: complete, each XBE read once.
    RunJobs(disk, &list, Focus{}, 10000);
    CheckThat("with every job done the list is complete", IsComplete(list) && GetProgress(list).read == 854 && GetProgress(list).entries == 854,
          std::to_string(GetProgress(list).read));
    CheckThat("each title's certificate was read once, and no picture unasked", disk.certificateReads.size() == 853 && disk.pictureReads.empty(),
          std::to_string(disk.certificateReads.size()));
    Check("nothing is left to choose", !ChooseJob(&list, Focus{}).has_value());
    nodes = ListTitleNodes(list, open);
    CheckThat("the title folder's row counts its titles", !nodes[0].loading && nodes[0].count == 852, std::to_string(nodes[0].count));
    Check("a title read later is found by its ID", std::string(FindTitleName(list, 0x58580000u + 777)) == "Game 777");

    // The list begun again (the title folders changed): a result of the list before is dropped.
    TitleList again;
    BeginList(&again, {TitleFolder{"E:\\Big", false}}, 32);
    std::optional<Job> names = ChooseJob(&again, Focus{});
    JobResult stale = RunJob(disk.Open(), *names);
    BeginList(&again, {TitleFolder{"E:\\Big", false}, TitleFolder{"E:\\Other", true}}, 32);
    TitlePicture picture;
    bool dropped = ApplyResult(&again, std::move(stale), &picture).kind == ResultKind::DROPPED;
    Check("a result of the list before is dropped", dropped && again.listedFolders.size() == 2 && again.listedFolders[0].entries.empty()
                                                        && again.listedFolders[0].state == ReadState::UNREAD);
    Check("the new list's title folders are rows at once", ListTitleNodes(again, open).size() == 3);
}

// Changes while the list is read: an upload into a title's folder reads that entry again and no other, a job that was
// under way for it is dropped, a new folder gets its row in its place by name, and a deleted one takes its titles along.
void CheckTitleChanges()
{
    using namespace dash::titles;
    using namespace dash::screen;
    TestDisk disk;
    MakeBigDisk(&disk);
    TitleList list;
    BeginList(&list, {TitleFolder{"E:\\Big", true}}, 32);
    OpenFolders open{TitleNodeKey("E:\\Big")};
    Focus focus;
    RunJobs(disk, &list, focus, 1);
    std::vector<TitleNode> nodes = ListTitleNodes(list, open);
    std::vector<int> wanted;
    FindFocus(nodes, static_cast<size_t>(FindNode(nodes, "Title 0005")), 1, &focus, &wanted);
    RunJobs(disk, &list, focus, 10);
    Check("in the deploy folder a title's folder is measured with its details", !disk.measured.empty() && disk.measured[0] == "E:\\Big\\Title 0005");
    Check("what the list shows of a file in a title's folder is the folder", FindShownPath(list, "E:\\Big\\Title 0005\\media\\a.bin"), "E:\\Big\\Title 0005");
    Check("and of the title folder itself, itself", FindShownPath(list, "e:\\big"), "e:\\big");
    Check("nothing of a path outside the title folders", FindShownPath(list, "E:\\Elsewhere\\x.xbe"), "");
    Check("nor of a name that only starts as the title folder's", FindShownPath(list, "E:\\Bigger\\x.xbe"), "");

    // A job reads Title 0300 while a client uploads into it: the job's result is dropped, and the entry is read again.
    nodes = ListTitleNodes(list, open);
    focus = Focus{};
    focus.urgent = nodes[static_cast<size_t>(FindNode(nodes, "Title 0300"))].entry;
    std::optional<Job> job = ChooseJob(&list, focus);
    Disk opened = disk.Open();
    JobResult underWay = RunJob(opened, *job);
    disk.folders["E:\\Big\\Title 0300"] = {File("default.xbe"), File("second.xbe")};
    Check("a change in a title's folder is something the list shows", MarkChanged(&list, "E:\\Big\\Title 0300"));
    TitlePicture picture;
    Check("the result of the job that was under way is dropped", ApplyResult(&list, std::move(underWay), &picture).kind == ResultKind::DROPPED);
    size_t certificatesBefore = disk.certificateReads.size();
    size_t listingsBefore = disk.listed.size();
    std::vector<std::string> chosen;
    std::optional<Job> next = ChooseJob(&list, focus);
    Check("the folder's names are listed again first", next.has_value() && next->kind == JobKind::NAMES && next->folder == "E:\\Big");
    ApplyResult(&list, RunJob(opened, *next), &picture);
    RunJobs(disk, &list, focus, 1, &chosen);
    Check("then the changed entry is read again", Join(chosen), "Title 0300");
    CheckThat("and nothing else was: one listing of the title folder, one of the title's, its two certificates",
          disk.listed.size() == listingsBefore + 2 && disk.certificateReads.size() == certificatesBefore + 2,
          std::to_string(disk.listed.size() - listingsBefore) + " " + std::to_string(disk.certificateReads.size() - certificatesBefore));
    nodes = ListTitleNodes(list, open);
    Check("the entries read before kept what was read of them", !nodes[static_cast<size_t>(FindNode(nodes, "Title 0005"))].unread
                                                                   && nodes[static_cast<size_t>(FindNode(nodes, "Title 0300"))].count == 2);

    // A new title's folder: its row is where its name puts it, and the rows before and after it are the same rows.
    size_t rowsBefore = nodes.size();
    std::vector<FolderEntry> entries = disk.folders["E:\\Big"];
    entries.push_back(Folder("Title 0005 b"));
    disk.folders["E:\\Big"] = entries;
    disk.folders["E:\\Big\\Title 0005 b"] = {File("default.xbe")};
    Check("an upload of a new title is a change of the title folder", MarkChanged(&list, FindShownPath(list, "E:\\Big\\Title 0005 b\\default.xbe")));
    RunJobs(disk, &list, Focus{}, 1);
    nodes = ListTitleNodes(list, open);
    int added = FindNode(nodes, "Title 0005 b");
    Check("a new folder's row is in its place by name, unread", nodes.size() == rowsBefore + 1 && added > 0 && nodes[static_cast<size_t>(added)].unread
                                                                   && nodes[static_cast<size_t>(added) - 1].label == "Title 0005"
                                                                   && nodes[static_cast<size_t>(added) + 1].label == "Title 0006");
    Check("the rows around it kept their details", !nodes[static_cast<size_t>(added) - 1].unread);

    // A title's folder deleted: its row and its titles go, the others stay where they are in the list.
    int gone = nodes[static_cast<size_t>(FindNode(nodes, "Title 0005"))].title;
    Check("the title is found by its ID while it is there", std::string(FindTitleName(list, 0x58580005u)) == "Game 5" && gone >= 0);
    entries.erase(std::remove_if(entries.begin(), entries.end(), [](const FolderEntry &entry) {
        return entry.name == "Title 0005";
    }), entries.end());
    disk.folders["E:\\Big"] = entries;
    disk.folders.erase("E:\\Big\\Title 0005");
    MarkChanged(&list, "E:\\Big\\Title 0005");
    size_t titlesBefore = list.titles.size();
    RunJobs(disk, &list, Focus{}, 1);
    nodes = ListTitleNodes(list, open);
    Check("a deleted folder's row is gone", nodes.size() == rowsBefore && FindNode(nodes, "Title 0005") == -1);
    Check("its title is in the list no more, and the others keep their numbers",
          !list.titles[static_cast<size_t>(gone)].listed && list.titles.size() == titlesBefore && FindTitleName(list, 0x58580005u).empty());
    Check("a change of something the list does not show is none", !MarkChanged(&list, "F:\\Other\\x.xbe"));
}

// The pictures the screen holds: those of the rows around the selection, asked for the nearest first, freed when the
// selection moves away, never more than MAX_TITLE_PICTURES, and a title without one is not asked again.
void CheckPictureSlots()
{
    using namespace dash::titles;
    using namespace dash::screen;
    TestDisk disk;
    MakeBigDisk(&disk);
    TitleList list;
    BeginList(&list, {TitleFolder{"E:\\Big", false}}, 16);
    OpenFolders open{TitleNodeKey("E:\\Big")};
    RunJobs(disk, &list, Focus{}, 10000);
    std::vector<TitleNode> nodes = ListTitleNodes(list, open);
    Focus focus;
    std::vector<int> wanted;
    size_t selected = static_cast<size_t>(FindNode(nodes, "Title 0100"));
    FindFocus(nodes, selected, 1, &focus, &wanted);
    CheckThat("the rows a picture is wanted for: the selected one and those around it",
              wanted.size() == 2 * PICTURE_ROWS + 1 && wanted[0] == nodes[selected].picture && wanted[1] == nodes[selected + 1].picture
                  && wanted[2] == nodes[selected - 1].picture,
              std::to_string(wanted.size()));
    PictureSlots slots;
    std::vector<int> released;
    Check("no slot is taken at first", slots.used == 0 && FindPictureSlot(slots, wanted[0]) == -1);
    PlanPictureSlots(&slots, wanted, &released, &focus.pictures);
    CheckThat("the pictures asked for are the nearest MAX_TITLE_PICTURES, the nearest first",
          focus.pictures.size() == MAX_TITLE_PICTURES && focus.pictures[0] == wanted[0] && released.empty(), std::to_string(focus.pictures.size()));
    // The jobs read them, scaled to the list's side; a title without a picture is marked so.
    Disk opened = disk.Open();
    TitlePicture picture;
    size_t held = 0;
    size_t without = 0;
    for (;;) {
        std::optional<Job> job = ChooseJob(&list, focus);
        if (!job)
            break;
        ResultOutcome outcome = ApplyResult(&list, RunJob(opened, *job), &picture);
        if (job->kind != JobKind::PICTURE || outcome.kind != ResultKind::PICTURE)
            break;
        if (!outcome.hasPicture) {
            without++;
            continue;
        }
        if (picture.width != 16 || picture.pixels.size() != 16 * 16 || TakePictureSlot(&slots, outcome.title) < 0)
            break;
        held++;
        // As the screen does when a picture's texture is made: what it still waits for is planned again.
        PlanPictureSlots(&slots, wanted, &released, &focus.pictures);
    }
    CheckThat("each picture asked for is read once, scaled to the list's side",
              disk.pictureReads.size() == MAX_TITLE_PICTURES && held + without == MAX_TITLE_PICTURES && slots.used == held,
              std::to_string(disk.pictureReads.size()) + " " + std::to_string(held) + " " + std::to_string(without));
    Check("the titles without a picture among them are marked", without >= 5 && list.titles[static_cast<size_t>(nodes[selected].picture)].pictureState
                                                                                     == PictureState::NONE);
    PlanPictureSlots(&slots, wanted, &released, &focus.pictures);
    size_t reads = disk.pictureReads.size();
    RunJobs(disk, &list, focus, 100);
    Check("a title without a picture is not read for one again", disk.pictureReads.size() == reads && released.empty());
    Check("the selected row's neighbour holds its picture", FindPictureSlot(slots, nodes[selected + 1].picture) >= 0);

    // The selection moves one row: one picture leaves, the others stay.
    FindFocus(nodes, selected + 1, 1, &focus, &wanted);
    PlanPictureSlots(&slots, wanted, &released, &focus.pictures);
    CheckThat("a step frees the picture that left the rows around the selection, and no other", released.size() <= 1 && slots.used >= held - 1,
          std::to_string(released.size()));
    // The selection jumps far away: every picture is freed, and the new rows' are asked for.
    size_t far = static_cast<size_t>(FindNode(nodes, "Title 0700"));
    FindFocus(nodes, far, 1, &focus, &wanted);
    size_t before = slots.used;
    PlanPictureSlots(&slots, wanted, &released, &focus.pictures);
    Check("far from the old rows every picture is freed", released.size() == before && slots.used == 0 && focus.pictures.size() == MAX_TITLE_PICTURES);
    Check("a freed title's picture is read again when its row comes back", list.titles[static_cast<size_t>(nodes[selected + 1].picture)].pictureState
                                                                              == PictureState::AVAILABLE);
    // Every slot taken: no more are given.
    ClearPictureSlots(&slots);
    bool allTaken = true;
    for (size_t index = 0; index < MAX_TITLE_PICTURES; index++)
        allTaken = allTaken && TakePictureSlot(&slots, static_cast<int>(1000 + index)) >= 0;
    Check("there are MAX_TITLE_PICTURES slots and no more", allTaken && slots.used == MAX_TITLE_PICTURES && TakePictureSlot(&slots, 5000) == -1);
    std::vector<int> twice = {1000, 1000, 2000, 2000};
    PlanPictureSlots(&slots, twice, &released, &focus.pictures);
    Check("a title wanted twice is asked for once, and held ones are not asked for", released.size() == MAX_TITLE_PICTURES - 1 && focus.pictures.size() == 1
                                                                                          && focus.pictures[0] == 2000);
}

// The answer to SITE TITLES says whether the list is complete, in a line a tool from before skips, and lists what was
// read so far in the tree's order.
void CheckTitlesReply()
{
    using namespace dash::titles;
    TestDisk disk;
    disk.folders["E:\\XODK-DEV"] = {Folder("zeta"), Folder("Alpha"), File("loose.xbe"), Folder("plain")};
    disk.folders["E:\\XODK-DEV\\zeta"] = {File("default.xbe")};
    disk.folders["E:\\XODK-DEV\\Alpha"] = {File("default.xbe")};
    disk.folders["E:\\XODK-DEV\\plain"] = {Folder("Inner")};
    disk.folders["E:\\XODK-DEV\\plain\\Inner"] = {File("default.xbe")};
    disk.certificateNames["E:\\XODK-DEV\\Alpha\\default.xbe"] = "Alpha\tOne";
    TitleList list;
    BeginList(&list, {TitleFolder{"E:\\XODK-DEV", true}, TitleFolder{"K:", false}}, 32);
    Check("before anything is read: loading, the title folders, no titles", FormatTitlesReply(list),
          "200-Titles\r\n scan\tloading\t0\t0\r\n folder\tE:\\XODK-DEV\tdeploy\tavailable\r\n folder\tK:\tother\tavailable\r\n200 End\r\n");
    RunJobs(disk, &list, Focus{}, 3);
    Check("while it is read: loading, with what was read so far", FormatTitlesReply(list),
          "200-Titles\r\n scan\tloading\t1\t4\r\n folder\tE:\\XODK-DEV\tdeploy\tavailable\r\n folder\tK:\tother\tunavailable\r\n"
          " title\tE:\\XODK-DEV\tE:\\XODK-DEV\\Alpha\\default.xbe\tAlpha One\r\n200 End\r\n");
    RunJobs(disk, &list, Focus{}, 100);
    AddListedFolder(&list, "E:\\XODK-DEV\\plain", "E:\\XODK-DEV", true);
    Check("an opened folder not read yet: loading again", FormatTitlesReply(list).find(" scan\tloading\t4\t4\r\n") != std::string::npos);
    RunJobs(disk, &list, Focus{}, 100);
    Check("complete: every title, in the tree's order, an opened plain folder's where the folder is", FormatTitlesReply(list),
          "200-Titles\r\n scan\tcomplete\t5\t5\r\n folder\tE:\\XODK-DEV\tdeploy\tavailable\r\n folder\tK:\tother\tunavailable\r\n"
          " title\tE:\\XODK-DEV\tE:\\XODK-DEV\\Alpha\\default.xbe\tAlpha One\r\n"
          " title\tE:\\XODK-DEV\tE:\\XODK-DEV\\plain\\Inner\\default.xbe\tInner\r\n"
          " title\tE:\\XODK-DEV\tE:\\XODK-DEV\\zeta\\default.xbe\tzeta\r\n"
          " title\tE:\\XODK-DEV\tE:\\XODK-DEV\\loose.xbe\tloose.xbe\r\n200 End\r\n");
}

// The deploy folder: each title's folder is measured once, the deploy folder itself never; its own XBE's size is the file's.
void CheckDeployFolderSizes()
{
    using namespace dash::titles;
    TestDisk disk;
    disk.folders["E:\\XODK-DEV"] = {File("loose.xbe", 4096), Folder("demo"), Folder("empty")};
    disk.folders["E:\\XODK-DEV\\demo"] = {File("default.xbe"), File("other.xbe")};
    disk.folders["E:\\XODK-DEV\\empty"] = {};
    TitleList list;
    ListFolder(disk.Open(), "E:\\XODK-DEV", "E:\\XODK-DEV", true, &list);
    Check("the deploy folder: folders' sizes measured, an XBE's its own", Summarise(list),
          "E:\\XODK-DEV\\demo\\default.xbe [demo] 5000 folder demo in E:\\XODK-DEV\n"
          "E:\\XODK-DEV\\demo\\other.xbe [demo] 5000 folder demo in E:\\XODK-DEV\n"
          "subfolder E:\\XODK-DEV\\empty\n"
          "E:\\XODK-DEV\\loose.xbe [loose.xbe] 4096 file in E:\\XODK-DEV\n"
          "read E:\\XODK-DEV\n");
    Check("a title's folder is measured once, the deploy folder never", Join(disk.measured), "E:\\XODK-DEV\\demo");
    // A drive's top folder as the deploy folder is not measured either.
    TestDisk drive;
    drive.folders["E:"] = {File("loose.xbe", 4096), Folder("demo")};
    drive.folders["E:\\demo"] = {File("default.xbe")};
    TitleList driveList;
    ListFolder(drive.Open(), "E:", "E:", true, &driveList);
    Check("a drive as the deploy folder is never measured whole", Join(drive.measured), "E:\\demo");
}

// A title folder that cannot be listed (no such drive, no such folder) is unavailable; one that is there and empty is not.
void CheckAvailability()
{
    using namespace dash::titles;
    TestDisk disk;
    disk.folders["E:\\Empty"] = {};
    disk.folders["E:\\Games"] = {Folder("Kart")};
    disk.folders["E:\\Games\\Kart"] = {File("default.xbe")};
    TitleList list;
    dash::titles::Disk opened = disk.Open();
    for (const char *folder : {"E:\\Games", "E:\\Empty", "K:", "E:\\Missing"})
        ListFolder(opened, folder, folder, false, &list);
    Check("the folders read, and those that could not be", Summarise(list),
          "E:\\Games\\Kart\\default.xbe [Kart] 0 folder Kart in E:\\Games\n"
          "read E:\\Games\nread E:\\Empty\nunavailable K:\nunavailable E:\\Missing\n");
    Check("a folder with titles is available", IsAvailable(list, "E:\\Games"));
    Check("an empty folder is available", IsAvailable(list, "E:\\Empty"));
    Check("a drive that is not there is unavailable", !IsAvailable(list, "K:"));
    Check("a folder that is not there is unavailable", !IsAvailable(list, "E:\\Missing"));
    Check("an unavailable folder was read all the same", IsListed(list, "K:", "K:"));
    // The folder is made (a deploy, an FTP client): the next list has it.
    disk.folders["E:\\Missing"] = {File("new.xbe")};
    TitleList again;
    ListFolder(opened, "E:\\Missing", "E:\\Missing", false, &again);
    Check("a folder made later is available in the next list", IsAvailable(again, "E:\\Missing") && again.titles.size() == 1);
}

void CheckTitlePaths()
{
    using namespace dash::titles;
    Check("a name in a folder", JoinPath("E:\\Games", "Kart"), "E:\\Games\\Kart");
    Check("a name in a drive's top folder", JoinPath("C:", "xboxdash.xbe"), "C:\\xboxdash.xbe");
    Check("a name in a drive's top folder with its backslash", JoinPath("C:\\", "xboxdash.xbe"), "C:\\xboxdash.xbe");
    Check("a drive as the screen names it", FormatTitleFolder("C:"), "C:\\");
    Check("a folder as the screen names it", FormatTitleFolder("E:\\XODK-DEV"), "E:\\XODK-DEV");
    Check("a title without a name: its folder's", GetFallbackName("E:\\XODK-DEV\\demo\\default.xbe"), "demo");
    Check("a title without a name in a drive's top folder: its file's", GetFallbackName("C:\\xboxdash.xbe"), "xboxdash.xbe");
}

// A title as CheckDelete sees it: in parent under the title folder location, in its own folder or (folder empty) without one.
dash::titles::InstalledTitle MakeTitle(const char *location, const char *parent, const char *folder, bool deployFolder)
{
    dash::titles::InstalledTitle title{};
    title.location = location;
    title.parent = parent;
    title.folder = folder;
    title.file = "default.xbe";
    title.ownsFolder = folder[0] != '\0';
    title.inDeployFolder = deployFolder;
    return title;
}

// What the dash may delete: a title's own folder under the deploy folder, at any depth, and nothing else.
void CheckDeleteRule()
{
    using namespace dash::titles;
    const std::vector<std::string> folders{"E:\\XODK-DEV", "F:\\Games", "E:", "E:\\XODK-DEV\\nested"};
    auto Ask = [&folders](const char *location, const char *parent, const char *folder, bool deployFolder) {
        return std::string(DescribeDeleteAnswer(CheckDelete(MakeTitle(location, parent, folder, deployFolder), folders)));
    };
    const std::string notDeploy = "ONLY THE DEPLOY TARGET'S TITLES CAN BE DELETED";
    const std::string noFolder = "ONLY A TITLE'S OWN FOLDER CAN BE DELETED";
    Check("deploy folder, a title's folder: deleted", Ask("E:\\XODK-DEV", "E:\\XODK-DEV", "demo", true), "");
    Check("deploy folder, a title's folder in a subfolder: deleted", Ask("E:\\XODK-DEV", "E:\\XODK-DEV\\ports", "demo", true), "");
    Check("deploy folder, a title's folder two subfolders down: deleted", Ask("E:\\XODK-DEV", "E:\\XODK-DEV\\ports\\old", "demo", true), "");
    Check("deploy folder, its own XBE: not deleted", Ask("E:\\XODK-DEV", "E:\\XODK-DEV", "", true), noFolder);
    Check("deploy folder, a subfolder's own XBE: not deleted", Ask("E:\\XODK-DEV", "E:\\XODK-DEV\\ports", "", true), noFolder);
    Check("another title folder, a title's folder: not deleted", Ask("F:\\Games", "F:\\Games", "Kart", false), notDeploy);
    Check("another title folder, a title's folder in a subfolder: not deleted", Ask("F:\\Games", "F:\\Games\\Racing", "Kart", false), notDeploy);
    Check("another title folder, its own XBE: not deleted", Ask("F:\\Games", "F:\\Games", "", false), notDeploy);
    Check("another title folder, a subfolder's own XBE: not deleted", Ask("F:\\Games", "F:\\Games\\Racing", "", false), notDeploy);
    Check("a drive as the deploy folder, a title's folder: deleted", Ask("E:", "E:", "demo", true), "");
    Check("a drive as the deploy folder, its own XBE: not deleted", Ask("E:", "E:", "", true), noFolder);
    Check("a drive that is not the deploy folder, its own XBE: not deleted", Ask("E:", "E:", "", false), notDeploy);
    Check("a title folder inside the deploy folder is not deleted as a title", Ask("E:", "E:", "xodk-dev", true), "A TITLE FOLDER CANNOT BE DELETED");
    Check("a title folder inside the deploy folder, by its other name", Ask("E:\\XODK-DEV", "E:\\XODK-DEV", "Nested\\", true),
          "A TITLE FOLDER CANNOT BE DELETED");
    // A title that claims a folder of its own without naming one would name the folder it is in: never deleted.
    InstalledTitle unnamed = MakeTitle("E:\\XODK-DEV", "E:\\XODK-DEV", "", true);
    unnamed.ownsFolder = true;
    Check("a title with no folder name: not deleted", std::string(DescribeDeleteAnswer(CheckDelete(unnamed, folders))), noFolder);
}

}  // namespace

// The XBOX LIVE tab's two panels: equal widths inside the tab's panel at both screen widths, with room for the
// profiles panel's three actions and for a service's name beside its radio buttons.
void CheckLiveSplit()
{
    using namespace dash::live_profiles;
    // The tab's panel is 418 units wide on a 640-unit canvas (right of a 200-unit card) and 570 on an 854-unit one.
    Split narrow = SplitPanel(214, 418, 6, 6);
    Check("640 wide: two panels of 200 units", narrow.leftX == 220 && narrow.leftWidth == 200 && narrow.rightX == 426 && narrow.rightWidth == 200);
    Check("640 wide: the right panel ends 6 units inside the tab's panel", narrow.rightX + narrow.rightWidth == 214 + 418 - 6);
    Split wide = SplitPanel(276, 570, 6, 6);
    Check("854 wide: two panels of 276 units", wide.leftX == 282 && wide.leftWidth == 276 && wide.rightX == 564 && wide.rightWidth == 276);
    Check("854 wide: the right panel ends 6 units inside the tab's panel", wide.rightX + wide.rightWidth == 276 + 570 - 6);
    Check("the gap between the two", narrow.rightX - (narrow.leftX + narrow.leftWidth) == 6 && wide.rightX - (wide.leftX + wide.leftWidth) == 6);
}

std::string DescribeSelection(const dash::live_profiles::Selection &selection)
{
    return selection.onActions ? "action " + std::to_string(selection.action) + " (profile " + std::to_string(selection.profile) + ")"
                               : "profile " + std::to_string(selection.profile);
}

// The profiles panel's highlight: along the list, from its last row to the actions and back, along the actions, and
// out to the services by left.
void CheckProfileSelection()
{
    using namespace dash::live_profiles;
    Check("entering a list starts on its first row", DescribeSelection(EnterSelection(3)), "profile 0");
    Check("entering an empty list starts on the actions", DescribeSelection(EnterSelection(0)), "action 0 (profile 0)");
    Selection selection;
    Check("up on the first profile stays", !MoveSelection(selection, Direction::UP, 3) && DescribeSelection(selection) == "profile 0");
    Check("right on a profile stays", !MoveSelection(selection, Direction::RIGHT, 3) && DescribeSelection(selection) == "profile 0");
    Check("down goes to the next profile", !MoveSelection(selection, Direction::DOWN, 3) && DescribeSelection(selection) == "profile 1");
    Check("left on a profile leaves for the services", MoveSelection(selection, Direction::LEFT, 3) && DescribeSelection(selection) == "profile 1");
    static_cast<void>(MoveSelection(selection, Direction::DOWN, 3));
    Check("down on the last profile goes to the actions",
          !MoveSelection(selection, Direction::DOWN, 3) && DescribeSelection(selection) == "action 0 (profile 2)");
    Check("down on the actions stays", !MoveSelection(selection, Direction::DOWN, 3) && DescribeSelection(selection) == "action 0 (profile 2)");
    Check("right goes to the next action, the last", !MoveSelection(selection, Direction::RIGHT, 3) && DescribeSelection(selection) == "action 1 (profile 2)");
    Check("right on the last action stays", !MoveSelection(selection, Direction::RIGHT, 3) && DescribeSelection(selection) == "action 1 (profile 2)");
    Check("left goes back along the actions", !MoveSelection(selection, Direction::LEFT, 3) && DescribeSelection(selection) == "action 0 (profile 2)");
    Check("left on the first action leaves for the services",
          MoveSelection(selection, Direction::LEFT, 3) && DescribeSelection(selection) == "action 0 (profile 2)");
    Check("up goes back to the profile that was highlighted", !MoveSelection(selection, Direction::UP, 3) && DescribeSelection(selection) == "profile 2");
    Check("a list that became shorter keeps the highlight inside it", DescribeSelection(ClampSelection(selection, 1)), "profile 0");
    Selection none;
    Check("without profiles the highlight is on the actions", DescribeSelection(ClampSelection(none, 0)), "action 0 (profile 0)");
    Check("and up stays on them", !MoveSelection(none, Direction::UP, 0) && DescribeSelection(none) == "action 0 (profile 0)");
}

std::string DescribeActions(const std::vector<dash::live_services::Service> &services, int highlighted, int active)
{
    using namespace dash::live_profiles;
    std::string text;
    for (Action action : {Action::ADD, Action::RECOVER, Action::DELETE_PROFILE}) {
        ActionState state = GetActionState(action, services, highlighted, active);
        text += std::string(action != Action::ADD ? "; " : "") + GetActionLabel(action) +
                (state.enabled ? " on" : state.unsupported ? " unsupported (" + state.hint + ")" : " off (" + state.hint + ")");
    }
    return text;
}

// REGISTER or UNREGISTER stands on every service's row but Default's and one without a domain, by whether the console
// holds an account of the service.
void CheckRegistrationButtons()
{
    using namespace dash::live_profiles;
    std::vector<dash::live_services::Service> services = dash::live_services::ListServices({}, false);
    services.push_back({"Other", "192.0.2.11", "0.0.0.0", ""});
    auto Describe = [&services](const std::vector<std::string> &domains) {
        std::string text;
        for (const dash::live_services::Service &service : services)
            text += !OffersRegistration(service) ? '-' : IsRegistered(service, domains) ? 'U' : 'R';
        return text;
    };
    Check("no account: REGISTER everywhere but at Default and a service without a domain", Describe({}), "-RRR-");
    Check("an account: UNREGISTER there, whatever the case of its domain", Describe({"Insignia.LIVE"}), "-RUR-");
    Check("two accounts", Describe({"xb.live", "team-assembly.com"}), "-URU-");
    Check("the question before a registration names the service", FormatRegisterQuestion("Insignia"), "REGISTER THIS CONSOLE WITH INSIGNIA?");
    auto DescribePressable = [&services](int active) {
        std::string text;
        for (int row = 0; row < static_cast<int>(services.size()); row++)
            text += CanPressRegistration(services, row, active) ? '1' : '0';
        return text;
    };
    Check("only the active service's button can be pressed; Default, a service without a domain and no active service have none",
          DescribePressable(2) + " " + DescribePressable(3) + " " + DescribePressable(0) + " " + DescribePressable(4) + " " + DescribePressable(-1),
          "00100 00010 00000 00000 00000");
    Check("the question before a login that logs another gamertag out", FormatLoginQuestion("Insignia", "TestPilot"), "LOG IN TO INSIGNIA USING TESTPILOT?");
    Check("which names the gamertag that is logged out for it", FormatLoginDetail("WingMate"), "LOGS OUT WINGMATE.");
    Check("the line at the top right", FormatLoginLine("TestPilot", "XODK Live"), "(TestPilot@XODK Live)");
    Check("the question before UNREGISTER names it", FormatUnregisterQuestion("Insignia"), "UNREGISTER FROM INSIGNIA?");
    Check("the alert says that the gamertags go too, and how many", FormatUnregisterAlert(2),
          "ALL GAMERTAGS FOR THIS SERVICE WILL ALSO BE DELETED (2).");
    Check("and nothing when there are none", FormatUnregisterAlert(0), "");
    Check("the log's line", DescribeUnregistered("Insignia", 0) + "|" + DescribeUnregistered("Insignia", 1) + "|" + DescribeUnregistered("Insignia", 2),
          "console unregistered from Insignia|console unregistered from Insignia, 1 gamertag deleted|"
          "console unregistered from Insignia, 2 gamertags deleted");
}

// ADD and RECOVER stand under the list, DELETE in the profile dialog; all act for the highlighted service, only
// while it is the active one. ADD and RECOVER are for the service with XODK's domain alone; another service's own
// dashboard or site does them.
void CheckProfileActions()
{
    std::vector<dash::live_services::Service> services = dash::live_services::ListServices({}, false);
    Check("the built-in services: Default, then three", services.size() == 4 && services[3].label == "XODK Live");
    Check("two actions under the list: ADD, then RECOVER",
          dash::live_profiles::ACTION_COUNT == 2 && static_cast<int>(dash::live_profiles::Action::ADD) == 0 &&
              static_cast<int>(dash::live_profiles::Action::RECOVER) == 1);
    Check("XODK Live highlighted and active", DescribeActions(services, 3, 3), "ADD on; RECOVER on; DELETE on");
    // A reason names the action of its own button.
    Check("XODK Live highlighted, another service active", DescribeActions(services, 3, 2),
          "ADD off (ENABLE XODK LIVE TO ADD); RECOVER off (ENABLE XODK LIVE TO RECOVER); DELETE off (ENABLE XODK LIVE TO DELETE)");
    // RECOVER is every service's that has a domain; ADD is XODK Live's alone.
    Check("another service with a domain highlighted and active", DescribeActions(services, 2, 2),
          "ADD unsupported (NOT CURRENTLY SUPPORTED); RECOVER on; DELETE on");
    Check("another service highlighted, XODK active", DescribeActions(services, 1, 3),
          "ADD unsupported (NOT CURRENTLY SUPPORTED); RECOVER off (ENABLE XB LIVE TO RECOVER); DELETE off (ENABLE XB LIVE TO DELETE)");
    // Default is like any other service that is not XODK's own.
    Check("Default highlighted and active", DescribeActions(services, 0, 0),
          "ADD unsupported (NOT CURRENTLY SUPPORTED); RECOVER unsupported (NOT CURRENTLY SUPPORTED); DELETE on");
    Check("Default highlighted, a service active", DescribeActions(services, 0, 3),
          "ADD unsupported (NOT CURRENTLY SUPPORTED); RECOVER unsupported (NOT CURRENTLY SUPPORTED); DELETE off (ENABLE DEFAULT TO DELETE)");
    Check("the reason of either button for them", dash::live_profiles::NOT_SUPPORTED, "NOT CURRENTLY SUPPORTED");
    Check("XODK Live is never unsupported, active or not",
          !dash::live_profiles::GetActionState(dash::live_profiles::Action::ADD, services, 3, 3).unsupported &&
              !dash::live_profiles::GetActionState(dash::live_profiles::Action::RECOVER, services, 3, 2).unsupported &&
              !dash::live_profiles::GetActionState(dash::live_profiles::Action::DELETE_PROFILE, services, 1, 1).unsupported);
    Check("custom DNS servers saved: no active service", DescribeActions(services, 3, -1),
          "ADD off (NO ACTIVE SERVICE); RECOVER off (NO ACTIVE SERVICE); DELETE off (NO ACTIVE SERVICE)");
    Check("custom DNS servers saved, another service highlighted", DescribeActions(services, 2, -1),
          "ADD unsupported (NOT CURRENTLY SUPPORTED); RECOVER off (NO ACTIVE SERVICE); DELETE off (NO ACTIVE SERVICE)");
    Check("custom DNS servers saved, Default highlighted", DescribeActions(services, 0, -1),
          "ADD unsupported (NOT CURRENTLY SUPPORTED); RECOVER unsupported (NOT CURRENTLY SUPPORTED); DELETE off (NO ACTIVE SERVICE)");
    Check("a row beyond the table is no service", DescribeActions(services, 9, 9), "ADD off (NO SERVICE); RECOVER off (NO SERVICE); DELETE off (NO SERVICE)");
    std::vector<dash::live_services::Service> own = dash::live_services::ListServices(
        {{"Renamed", "192.0.2.1", "0.0.0.0", "Team-Assembly.COM"}, {"XODK", "192.0.2.2", "0.0.0.0", ""}}, true);
    Check("a renamed line with the domain, in other capitals, is the service", DescribeActions(own, 1, 1), "ADD on; RECOVER on; DELETE on");
    Check("the name without the domain is not", DescribeActions(own, 2, 2),
          "ADD unsupported (NOT CURRENTLY SUPPORTED); RECOVER unsupported (NOT CURRENTLY SUPPORTED); DELETE on");
    // RECOVER at a service other than XODK Live goes by the console's account; XODK Live's buttons do not.
    using dash::live_profiles::AccountState;
    auto DescribeRecover = [&services](int highlighted, int active, AccountState account) {
        dash::live_profiles::ActionState state =
            dash::live_profiles::GetActionState(dash::live_profiles::Action::RECOVER, services, highlighted, active, account);
        return std::string(state.enabled ? "on" : "off") + (state.accountBlocked ? " amber" : "") + " (" + state.hint + ")";
    };
    Check("another service, active, the console's account its own", DescribeRecover(1, 1, AccountState{true}), "on ()");
    Check("the console's account another's, none or unread", DescribeRecover(1, 1, AccountState{false}),
          "off amber (CONSOLE NOT REGISTERED WITH XB LIVE)");
    Check("a service that is not active keeps its own reason, whatever the account", DescribeRecover(1, 3, AccountState{false}),
          "off (ENABLE XB LIVE TO RECOVER)");
    std::string ownButtons;
    for (AccountState account : {AccountState{true}, AccountState{false}}) {
        ownButtons += DescribeRecover(3, 3, account) + " ";
        ownButtons += dash::live_profiles::GetActionState(dash::live_profiles::Action::ADD, services, 3, 3, account).enabled ? "add on | " : "add off | ";
    }
    Check("XODK Live's ADD and RECOVER do not go by the account", ownButtons, "on () add on | on () add on | ");
    Check("ADD at another service stays unsupported, and DELETE does not go by the account",
          dash::live_profiles::GetActionState(dash::live_profiles::Action::ADD, services, 1, 1, AccountState{false}).unsupported &&
              dash::live_profiles::GetActionState(dash::live_profiles::Action::DELETE_PROFILE, services, 1, 1, AccountState{false}).enabled);
    Check("Default's RECOVER stays unsupported", DescribeRecover(0, 0, AccountState{false}), "off (NOT CURRENTLY SUPPORTED)");
    Check("the question before a service is enabled names it", dash::live_profiles::FormatEnableQuestion("Xb Live"),
          "ENABLE XBOX LIVE SERVICE XB LIVE?");
    Check("and says the network restarts", std::string(dash::live_profiles::ENABLE_DETAIL), "THE NETWORK RESTARTS.");
}

// A profile's facts as the profile dialog lists them, a fact a line.
std::string DescribeFacts(const dash::live_profiles::Profile &profile, const std::vector<dash::live_services::Service> &services)
{
    std::string lines;
    for (const dash::live_profiles::Fact &fact : dash::live_profiles::ListProfileFacts(profile, services))
        lines += (lines.empty() ? "" : "\n") + fact.label + "  " + fact.value;
    return lines;
}

// What a row and the profile dialog say of a profile: never the key or the pass code's inputs, which a Profile does
// not hold.
void CheckProfileDetails()
{
    using namespace dash::live_profiles;
    Check("a user's id in hex", FormatUserId(0x0009000000000ABC), "0009000000000ABC");
    Check("no sign-in time", FormatSignInTime(0), "NEVER");
    Check("the first minute of 1970", FormatSignInTime(116444736000000000ULL), "1970-01-01 00:00 UTC");
    Check("a time in a leap year", FormatSignInTime(133536853450000000ULL), "2024-02-29 13:02 UTC");
    Check("a row's line with a pass code", DescribePasscode(true), "PASS CODE SET");
    Check("and without", DescribePasscode(false), "NO PASS CODE");
    Profile profile;
    profile.id = 0x0009000000000ABC;
    profile.gamertag = "Test Pilot";
    profile.requiresPasscode = true;
    profile.verified = true;
    profile.domain = "example.net";
    profile.realm = "Example.Net";
    profile.slot = 2;
    profile.lastSignInTime = 133536853450000000ULL;
    const std::vector<dash::live_services::Service> services = dash::live_services::ListServices(
        {{"No Domain", "192.0.2.1", "0.0.0.0", ""}, {"Example Live", "192.0.2.2", "0.0.0.0", "EXAMPLE.net"}}, true);
    Check("the facts of a profile, its gamertag as stored", DescribeFacts(profile, services),
          "GAMERTAG  Test Pilot\nUSER ID  0009000000000ABC\nDOMAIN  EXAMPLE.NET\nSERVICE  EXAMPLE LIVE\nREALM  EXAMPLE.NET\nPASS CODE  SET\n"
          "ACCOUNT SLOT  3 OF 8\nLAST LOGIN  2024-02-29 13:02 UTC\nRECORD  VALID");
    profile.requiresPasscode = false;
    profile.lastSignInTime = 0;
    profile.slot = 7;
    Check("without a pass code and a sign-in, of no service in the table", DescribeFacts(profile, {}),
          "GAMERTAG  Test Pilot\nUSER ID  0009000000000ABC\nDOMAIN  EXAMPLE.NET\nREALM  EXAMPLE.NET\nPASS CODE  NONE\nACCOUNT SLOT  8 OF 8\n"
          "LAST LOGIN  NEVER\nRECORD  VALID");
    profile.verified = false;
    Check("a profile whose record could not be read", DescribeFacts(profile, services),
          "GAMERTAG  Test Pilot\nUSER ID  0009000000000ABC\nRECORD  NOT VALID");
    Check("the delete question names the gamertag", FormatDeleteQuestion("Test Pilot"), "DELETE TEST PILOT?");
    Check("and has one line under it", std::string(DELETE_DETAIL), "REMOVES THE PROFILE FROM THIS CONSOLE.");
}

// A width of one unit a character, for the rows' fitting.
float CountCharacters(std::string_view text)
{
    return static_cast<float>(text.size());
}

// A profile's row: the gamertag and its domain in brackets, as stored; the bracket part is what is shortened.
void CheckProfileRows()
{
    using namespace dash::live_profiles;
    Check("the gamertag and the domain as stored", FormatProfileRow("TestPilot", "Example.Net", 40, CountCharacters), "TestPilot (Example.Net)");
    Check("exactly the width", FormatProfileRow("TestPilot", "Example.Net", 23, CountCharacters), "TestPilot (Example.Net)");
    Check("a unit less: the domain is shortened", FormatProfileRow("TestPilot", "Example.Net", 22, CountCharacters), "TestPilot (Example...)");
    Check("further", FormatProfileRow("TestPilot", "Example.Net", 16, CountCharacters), "TestPilot (Ex..)");
    Check("none of the domain left", FormatProfileRow("TestPilot", "Example.Net", 14, CountCharacters), "TestPilot (..)");
    Check("no room for the brackets: the gamertag alone", FormatProfileRow("TestPilot", "Example.Net", 13, CountCharacters), "TestPilot");
    Check("the gamertag is never shortened here", FormatProfileRow("TestPilot", "Example.Net", 4, CountCharacters), "TestPilot");
    Check("a profile without a domain", FormatProfileRow("TestPilot", "", 40, CountCharacters), "TestPilot");
}

// The XBOX LIVE tab is in use only while the network runs with a cable in; else it says why in the console card's words.
void CheckLiveAvailability()
{
    using namespace dash::live_profiles;
    auto Describe = [](bool running, bool stopped, bool cableOut, bool manualAddress) {
        Availability availability = GetAvailability(NetworkFacts{running, stopped, cableOut, manualAddress});
        return std::string(availability.enabled ? "enabled" : "disabled: ") + availability.reason;
    };
    Check("a running network with a cable", Describe(true, false, false, false), "enabled");
    Check("a running network with a fixed address", Describe(true, false, false, true), "enabled");
    Check("a running network without link", Describe(true, false, true, false), "disabled: NO CABLE");
    Check("a network that waits for DHCP", Describe(false, false, false, false), "disabled: WAITING FOR DHCP");
    Check("a network that applies a fixed address", Describe(false, false, false, true), "disabled: APPLYING STATIC ADDRESS");
    Check("a network stopped for a launch", Describe(false, true, false, false), "disabled: NO NETWORK");
}

// The gamertags of the profiles the service on row lists, in the list's order.
std::string ListGamertags(const std::vector<dash::live_profiles::Profile> &profiles, const std::vector<dash::live_services::Service> &services, int row)
{
    std::string names;
    for (int index : dash::live_profiles::ListServiceProfiles(profiles, services, row))
        names += (names.empty() ? "" : ", ") + profiles[static_cast<size_t>(index)].gamertag;
    return names;
}

// The profiles panel lists the highlighted service's profiles, by the domain in each: a service with a domain its
// own, Default the original service's, a service without a domain the ones that are nobody's.
void CheckServiceProfiles()
{
    using namespace dash::live_profiles;
    using dash::live_services::FindDomainService;
    using dash::live_services::IsSameDomain;
    const std::vector<dash::live_services::Service> services = dash::live_services::ListServices(
        {{"No Domain", "192.0.2.1", "0.0.0.0", ""}, {"Example Live", "192.0.2.2", "0.0.0.0", "example.net"},
         {"Other Live", "192.0.2.3", "0.0.0.0", "other.example"}}, true);
    Check("domains compare without regard to case", IsSameDomain("Example.NET", "example.net") && !IsSameDomain("example.net", "example.org"));
    Check("two empty domains are not the same", !IsSameDomain("", ""));
    Check("the service of a domain", FindDomainService(services, "OTHER.example") == 3 && FindDomainService(services, "nowhere.example") == -1);
    Check("no domain is no service's", FindDomainService(services, "") == -1);
    const std::vector<dash::live_services::Service> builtIn = dash::live_services::ListServices({}, false);
    Check("the built-in domains", FindDomainService(builtIn, "XB.Live") == 1 && FindDomainService(builtIn, "insignia.live") == 2 &&
                                      FindDomainService(builtIn, "Team-Assembly.com") == 3);

    std::vector<Profile> profiles(6);
    const char *names[] = {"Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot"};
    const char *domains[] = {"example.net", "XBOX.com", "nowhere.example", "EXAMPLE.NET", "", "other.example"};
    for (size_t index = 0; index < profiles.size(); index++) {
        profiles[index].gamertag = names[index];
        profiles[index].domain = domains[index];
    }
    Check("the original service's domain", std::string(dash::live_services::ORIGINAL_DOMAIN), "xbox.com");
    Check("a service with a domain lists the profiles that hold it, case ignored", ListGamertags(profiles, services, 2), "Alpha, Delta");
    Check("another service its own", ListGamertags(profiles, services, 3), "Foxtrot");
    std::vector<Profile> capitals = profiles;
    capitals[5].domain = "OTHER.EXAMPLE";
    capitals[5].realm = "EXAMPLE.NET";
    Check("a domain in capitals is the same service's, and the realm is never looked at", ListGamertags(capitals, services, 3) == "Foxtrot" &&
                                                                                           ListGamertags(capitals, services, 2) == "Alpha, Delta");
    Check("Default lists the original service's profiles", ListGamertags(profiles, services, 0), "Bravo");
    Check("a service without a domain lists the profiles of no service, one without a domain among them", ListGamertags(profiles, services, 1),
          "Charlie, Echo");
    Check("a row beyond the table lists none", ListGamertags(profiles, services, 9).empty() && ListGamertags(profiles, services, -1).empty());
    Check("no profiles, none listed", ListGamertags({}, services, 0).empty());
    Check("only the list of a service without a domain shows domains",
          !ShowsDomains(services, 0) && ShowsDomains(services, 1) && !ShowsDomains(services, 2) && !ShowsDomains(services, 9));
    Check("the panel's heading names no service", std::string(HEADING), "REGISTERED GAMERTAGS");
    Check("the list's text without profiles", std::string(NO_PROFILES), "NO PROFILES");
}

const char *NameStep(dash::profile_creation::Step step)
{
    using dash::profile_creation::Step;
    switch (step) {
    case Step::ASK_KEY:
        return "ask key";
    case Step::PAGE:
        return "page";
    case Step::REQUESTING:
        return "requesting";
    case Step::REGISTERING:
        return "registering";
    case Step::CREATING:
        return "creating";
    case Step::DONE:
        return "done";
    }
    return "";
}

// The steps ADD goes through for a run of answers, from the first question, whose answer chooses the path.
std::string WalkSteps(std::initializer_list<dash::profile_creation::Answer> answers)
{
    using namespace dash::profile_creation;
    Step step = Step::ASK_KEY;
    Path path = Path::REQUEST;
    std::string walked = NameStep(step);
    for (Answer answer : answers) {
        if (step == Step::ASK_KEY && answer != Answer::BACK)
            path = ChoosePath(answer);
        step = GetNextStep(step, path, answer);
        walked += std::string(" > ") + NameStep(step);
    }
    return walked;
}

// ADD: the first question chooses the path and each path is one page. Without a key a registration is requested;
// with one the console is registered with the key, then the profile created. A request that did not succeed goes
// back to the page.
void CheckProfileCreationSteps()
{
    using namespace dash::profile_creation;
    const Answer yes = Answer::ACCEPTED;
    const Answer no = Answer::DECLINED;
    const Answer failed = Answer::REJECTED;
    const Answer back = Answer::BACK;
    Check("yes has a key, no requests a registration", ChoosePath(yes) == Path::COMPLETE && ChoosePath(no) == Path::REQUEST);
    Check("a key: the page, the console's registration, the creation", WalkSteps({yes, yes, yes, yes}),
          "ask key > page > registering > creating > done");
    Check("no key: the page, the request for a registration", WalkSteps({no, yes, yes}), "ask key > page > requesting > done");
    Check("B on the first question leaves ADD", WalkSteps({back}), "ask key > done");
    Check("B on the page goes back to the first question", WalkSteps({yes, back, no}), "ask key > page > ask key > page");
    Check("a registration that is refused goes back to the page: no creation", WalkSteps({yes, yes, failed}), "ask key > page > registering > page");
    Check("a creation that is refused goes back to the page, and the next try registers again", WalkSteps({yes, yes, yes, failed, yes}),
          "ask key > page > registering > creating > page > registering");
    Check("a request that is refused goes back to its page", WalkSteps({no, yes, failed, yes, yes}),
          "ask key > page > requesting > page > requesting > done");
    Check("the steps' requests", GetStepRequest(Step::REQUESTING) == Request::REGISTRATION_REQUEST &&
                                     GetStepRequest(Step::REGISTERING) == Request::CONSOLE_REGISTRATION &&
                                     GetStepRequest(Step::CREATING) == Request::CREATION);
    Check("the pages' titles and buttons", std::string(CREATE_TITLE) + " / " + CREATE_BUTTON + " / " + REQUEST_TITLE + " / " + REQUEST_BUTTON,
          "CREATE PROFILE / CREATE / REQUEST REGISTRATION / REQUEST");
    Check("the waits", std::string(GetWaitTitle(Request::REGISTRATION_REQUEST)) + " / " + GetWaitTitle(Request::RECOVERY_KEY_REQUEST) + " / " +
                           GetWaitTitle(Request::CONSOLE_REGISTRATION) + " / " + GetWaitTitle(Request::RECOVERY_REGISTRATION) + " / " +
                           GetWaitTitle(Request::CREATION) + " / " + GetWaitTitle(Request::RECOVERY),
          "REQUESTING REGISTRATION... / REQUESTING RECOVERY KEY... / REGISTERING CONSOLE... / REGISTERING CONSOLE... / CREATING PROFILE... / "
          "RECOVERING PROFILE...");
}

// The sealed registration interface of a service, by its domain.
void CheckRegistrationEndpoints()
{
    using dash::live_registration::Endpoints;
    using dash::live_registration::FindEndpoints;
    const Endpoints *xodk = FindEndpoints("Team-Assembly.COM");
    Check("XODK Live's endpoints are found by its domain, case ignored", xodk != nullptr);
    if (xodk == nullptr)
        return;
    Check("its port and paths", std::to_string(xodk->port) + " " + std::string(xodk->requestPath) + " " + std::string(xodk->recoveryPath) + " " +
                                    std::string(xodk->consolePath),
          "80 /api/v1/registrations/request/sealed /api/v1/recovery/request/sealed /api/v1/xbox/sealed");
    Check("its public key is PEM text of an RSA key of 2048 bits", xodk->publicKey.starts_with("-----BEGIN PUBLIC KEY-----\n") &&
                                                                       xodk->publicKey.ends_with("-----END PUBLIC KEY-----\n") &&
                                                                       xodk->publicKey.size() == 451);
    Check("another service has none", FindEndpoints("insignia.live") == nullptr && FindEndpoints("") == nullptr);
    const std::vector<dash::live_services::Service> builtIn = dash::live_services::ListServices({}, false);
    Check("the shipped XODK Live line has the domain the endpoints are found by", FindEndpoints(builtIn[3].domain) == xodk);
}

// A page's line and button, as "hint: TEXT", "reason: TEXT" or "none", then "| button on" or "| button off".
std::string DescribePage(std::initializer_list<dash::profile_creation::FieldText> fields, int selected)
{
    std::vector<dash::profile_creation::FieldText> texts(fields);
    dash::profile_creation::PageState state = dash::profile_creation::GetPageState(texts, selected);
    std::string line = state.line.empty() ? "none" : (state.isHint ? "hint: " : "reason: ") + state.line;
    return line + (state.complete ? " | button on" : " | button off");
}

// Each field says why its text does not pass, the first cause first, and what it looks like while it is empty and
// highlighted.
void CheckProfilePageRules()
{
    using namespace dash::profile_creation;
    auto problem = [](FieldKind kind, std::string_view text) {
        return GetFieldProblem(kind, text);
    };
    Check("gamertag: none", problem(FieldKind::GAMERTAG, ""), "GAMERTAG NEEDED");
    Check("gamertag: too long", problem(FieldKind::GAMERTAG, "ABCDEFGHIJKLMNOP"), "GAMERTAG: MAX 15 CHARACTERS");
    Check("gamertag: a character it does not take", problem(FieldKind::GAMERTAG, "Test-Pilot"), "GAMERTAG: LETTERS, DIGITS, SPACE, UNDERSCORE ONLY");
    Check("gamertag: its first character", problem(FieldKind::GAMERTAG, "_pilot"), "GAMERTAG: START WITH A LETTER OR DIGIT");
    Check("gamertag: a space at the end", problem(FieldKind::GAMERTAG, "Pilot "), "GAMERTAG: NO SPACE AT THE END");
    Check("gamertag: two spaces together", problem(FieldKind::GAMERTAG, "Test  Pilot"), "GAMERTAG: NO DOUBLE SPACE");
    Check("gamertag: the first cause wins", problem(FieldKind::GAMERTAG, " Test  Pilot- "), "GAMERTAG: LETTERS, DIGITS, SPACE, UNDERSCORE ONLY");
    Check("gamertag: one that passes", problem(FieldKind::GAMERTAG, "Test Pilot").empty());
    Check("e-mail: none", problem(FieldKind::EMAIL, ""), "E-MAIL NEEDED");
    Check("e-mail: too long", problem(FieldKind::EMAIL, std::string(117, 'a') + "@example.net"), "E-MAIL: MAX 128 CHARACTERS");
    Check("e-mail: a space", problem(FieldKind::EMAIL, "test pilot@example.net"), "E-MAIL: NO SPACES");
    Check("e-mail: no @", problem(FieldKind::EMAIL, "example.net"), "E-MAIL: NEEDS NAME@DOMAIN");
    Check("e-mail: nothing before the @", problem(FieldKind::EMAIL, "@example.net"), "E-MAIL: NEEDS NAME@DOMAIN");
    Check("e-mail: nothing after the @", problem(FieldKind::EMAIL, "pilot@"), "E-MAIL: NEEDS NAME@DOMAIN");
    Check("e-mail: two @", problem(FieldKind::EMAIL, "a@b@example.net"), "E-MAIL: NEEDS NAME@DOMAIN");
    Check("e-mail: no dot after the @", problem(FieldKind::EMAIL, "pilot@example"), "E-MAIL: NEEDS A DOT AFTER @");
    Check("e-mail: a dot right after the @, or at the end", problem(FieldKind::EMAIL, "pilot@.net") == "E-MAIL: NEEDS A DOT AFTER @" &&
                                                                problem(FieldKind::EMAIL, "pilot@example.") == "E-MAIL: NEEDS A DOT AFTER @");
    Check("e-mail: one that passes", problem(FieldKind::EMAIL, "pilot@example.net").empty());
    Check("confirmation: another address", GetFieldProblem(FieldKind::EMAIL_CONFIRMATION, "pilot@example.org", "pilot@example.net"),
          "ADDRESSES DO NOT MATCH");
    Check("confirmation: the same address in other capitals", GetFieldProblem(FieldKind::EMAIL_CONFIRMATION, "PILOT@example.NET", "pilot@example.net").empty());
    Check("registration key: none, or the pattern's dash alone", problem(FieldKind::REGISTRATION_KEY, "") == "REGISTRATION KEY NEEDED" &&
                                                                     problem(FieldKind::REGISTRATION_KEY, "-") == "REGISTRATION KEY NEEDED");
    Check("registration key: how many are typed", problem(FieldKind::REGISTRATION_KEY, "2345-678"), "KEY: 7 OF 16 DIGITS");
    Check("registration key: not a digit", problem(FieldKind::REGISTRATION_KEY, "2345-6789-ABCD-EFGH"), "KEY: DIGITS ONLY");
    Check("registration key: one that passes, with its dashes, with spaces and without",
          problem(FieldKind::REGISTRATION_KEY, "1234-5678-9012-3456").empty() && problem(FieldKind::REGISTRATION_KEY, "1234 5678 9012 3456").empty() &&
              problem(FieldKind::REGISTRATION_KEY, "1234567890123456").empty());
    Check("registration key: the old form of twelve characters is no key any more", problem(FieldKind::REGISTRATION_KEY, "2345-6789-ABCD"),
          "KEY: DIGITS ONLY");
    Check("the two keys are checked alike but for the name of the one that is missing",
          problem(FieldKind::REGISTRATION_KEY, "0123-4") == problem(FieldKind::RECOVERY_KEY, "0123-4") &&
              problem(FieldKind::REGISTRATION_KEY, "0123-4567-8901-2345") == problem(FieldKind::RECOVERY_KEY, "0123-4567-8901-2345"));
    Check("recovery key: none", problem(FieldKind::RECOVERY_KEY, ""), "RECOVERY KEY NEEDED");
    Check("recovery key: how many are typed", problem(FieldKind::RECOVERY_KEY, "0123-4"), "KEY: 5 OF 16 DIGITS");
    Check("recovery key: not a digit", problem(FieldKind::RECOVERY_KEY, "0123-4567-89AB-CDEF"), "KEY: DIGITS ONLY");
    Check("recovery key: one that passes, with its dashes and without",
          problem(FieldKind::RECOVERY_KEY, "0123-4567-8901-2345").empty() && problem(FieldKind::RECOVERY_KEY, "0123456789012345").empty());
    Check("recovery key: ten digits are no key any more", problem(FieldKind::RECOVERY_KEY, "0123456789"), "KEY: 10 OF 16 DIGITS");
    Check("the hints", std::string(GetFieldHint(FieldKind::GAMERTAG)) + " / " + GetFieldHint(FieldKind::EMAIL) + " / " +
                           GetFieldHint(FieldKind::EMAIL_CONFIRMATION) + " / " + GetFieldHint(FieldKind::REGISTRATION_KEY) + " / " +
                           GetFieldHint(FieldKind::RECOVERY_KEY),
          "1-15 LETTERS, DIGITS, SPACE, UNDERSCORE / NAME@DOMAIN / NAME@DOMAIN / 16 DIGITS, AS THE SERVICE GAVE IT / 16 DIGITS, AS THE SERVICE GAVE IT");

    // CREATE PROFILE: the gamertag and the registration key; the button is row 2.
    const FieldKind tag = FieldKind::GAMERTAG;
    const FieldKind key = FieldKind::REGISTRATION_KEY;
    Check("create: nothing typed, the gamertag highlighted: its hint", DescribePage({{tag, ""}, {key, ""}}, 0),
          "hint: 1-15 LETTERS, DIGITS, SPACE, UNDERSCORE | button off");
    Check("create: nothing typed, the key highlighted: its hint", DescribePage({{tag, ""}, {key, ""}}, 1),
          "hint: 16 DIGITS, AS THE SERVICE GAVE IT | button off");
    Check("create: a bad gamertag highlighted: why", DescribePage({{tag, "Pilot "}, {key, ""}}, 0), "reason: GAMERTAG: NO SPACE AT THE END | button off");
    Check("create: a good gamertag highlighted, no key: the key is needed", DescribePage({{tag, "Test Pilot"}, {key, ""}}, 0),
          "reason: REGISTRATION KEY NEEDED | button off");
    Check("create: the empty key highlighted beside a bad gamertag: the key's hint", DescribePage({{tag, "Pilot "}, {key, ""}}, 1),
          "hint: 16 DIGITS, AS THE SERVICE GAVE IT | button off");
    Check("create: a key the pattern left with its dash alone is empty", DescribePage({{tag, "Test Pilot"}, {key, "-"}}, 1),
          "hint: 16 DIGITS, AS THE SERVICE GAVE IT | button off");
    Check("create: a short key highlighted: how many", DescribePage({{tag, "Test Pilot"}, {key, "2345-6789-"}}, 1),
          "reason: KEY: 8 OF 16 DIGITS | button off");
    Check("create: the first field's reason comes first", DescribePage({{tag, "Test  Pilot"}, {key, "2345"}}, 1),
          "reason: GAMERTAG: NO DOUBLE SPACE | button off");
    Check("create: both pass", DescribePage({{tag, "Test Pilot"}, {key, "2345-6789-0123-4567"}}, 2), "none | button on");
    // REQUEST REGISTRATION: the address twice.
    const FieldKind mail = FieldKind::EMAIL;
    const FieldKind again = FieldKind::EMAIL_CONFIRMATION;
    Check("request: nothing typed", DescribePage({{mail, ""}, {again, ""}}, 0), "hint: NAME@DOMAIN | button off");
    Check("request: not an address", DescribePage({{mail, "pilot@example"}, {again, ""}}, 0), "reason: E-MAIL: NEEDS A DOT AFTER @ | button off");
    Check("request: the confirmation empty and highlighted", DescribePage({{mail, "pilot@example.net"}, {again, ""}}, 1),
          "hint: NAME@DOMAIN | button off");
    Check("request: the confirmation empty, the address highlighted", DescribePage({{mail, "pilot@example.net"}, {again, ""}}, 0),
          "reason: ADDRESSES DO NOT MATCH | button off");
    Check("request: the confirmation differs", DescribePage({{mail, "pilot@example.net"}, {again, "pilot@example.org"}}, 1),
          "reason: ADDRESSES DO NOT MATCH | button off");
    Check("request: the same address in other capitals", DescribePage({{mail, "Pilot@Example.net"}, {again, "pilot@EXAMPLE.NET"}}, 2),
          "none | button on");
    // RECOVER's pages.
    const FieldKind recovery = FieldKind::RECOVERY_KEY;
    Check("send key: no gamertag", DescribePage({{tag, ""}}, 0), "hint: 1-15 LETTERS, DIGITS, SPACE, UNDERSCORE | button off");
    Check("send key: a gamertag", DescribePage({{tag, "Test Pilot"}}, 1), "none | button on");
    Check("recover: the empty key highlighted", DescribePage({{tag, "Test Pilot"}, {recovery, ""}}, 1), "hint: 16 DIGITS, AS THE SERVICE GAVE IT | button off");
    Check("recover: a short key", DescribePage({{tag, "Test Pilot"}, {recovery, "0123-4"}}, 1), "reason: KEY: 5 OF 16 DIGITS | button off");
    Check("recover: both pass", DescribePage({{tag, "Test Pilot"}, {recovery, "0123-4567-8901-2345"}}, 2), "none | button on");
}

// What is typed is checked before the service is asked: the service's gamertag rule, an e-mail address's form, and
// a registration key's alphabet and length.
void CheckProfileCreationTexts()
{
    using namespace dash::profile_creation;
    for (const char *good : {"A", "Test Pilot", "9lives", "a_b c_d", "ABCDEFGHIJKLMNO", "x_"})
        Check(std::string("a gamertag: \"") + good + "\"", IsGamertagAllowed(good));
    for (const char *bad : {"", " Pilot", "_pilot", "Pilot ", "Test  Pilot", "ABCDEFGHIJKLMNOP", "Test-Pilot", "Pil\xC3\xB6t", "a.b", "a\tb"})
        Check(std::string("not a gamertag: \"") + bad + "\"", !IsGamertagAllowed(bad));
    for (const char *good : {"a@b.c", "test.pilot+xbox@example.net", "A_B-C@sub.example.org"})
        Check(std::string("an e-mail address: ") + good, IsEmailAllowed(good));
    for (const char *bad : {"", "example.net", "@example.net", "pilot@", "pilot@example", "pilot@.net", "pilot@example.", "a@b@example.net",
                            "test pilot@example.net", "pil\xC3\xB6t@example.net"})
        Check(std::string("not an e-mail address: \"") + bad + "\"", !IsEmailAllowed(bad));
    Check("an e-mail address of 128 bytes", IsEmailAllowed(std::string(116, 'a') + "@example.net"));
    Check("one of 129 bytes is too long", !IsEmailAllowed(std::string(117, 'a') + "@example.net"));
    for (const char *good : {"1234-5678-9012-3456", "1234567890123456", "1234 5678 9012 3456"})
        Check(std::string("a registration key: ") + good, IsKeyAllowed(good));
    for (const char *bad : {"", "-", "1234-5678-9012-345", "1234-5678-9012-34567", "ABCD-EFGH-JKMN", "1234-5678-9012-345A", "1234_5678_9012_3456"})
        Check(std::string("not a registration key: \"") + bad + "\"", !IsKeyAllowed(bad));
    Check("the key is sent as its digits alone, without the dashes the keyboard wrote and without spaces",
          FormatKey(" 1234-5678 9012-3456 "), "1234567890123456");
    Check("the other form, with the dashes", FormatKey("1234567890123456", true), "1234-5678-9012-3456");
    Check("the keyboard takes the key with its three dashes", KEY_LENGTH == KEY_DIGITS + 3 && std::string(KEY_PATTERN).size() == KEY_LENGTH);
    Check("the key's pattern is the form it is mailed in", std::string(KEY_PATTERN), "____-____-____-____");
    Check("the recovery key has the registration key's field: one pattern, one length",
          std::string(dash::profile_recovery::KEY_PATTERN) == KEY_PATTERN && dash::profile_recovery::KEY_LENGTH == KEY_LENGTH &&
              dash::profile_recovery::KEY_DIGITS == KEY_DIGITS);
}

// No result of Live reads as a bare failure: every one maps to an outcome whose notice names the step that failed and
// says what went wrong, in the dash's words or, for a result the dash has none for, in Live's with the codes. Where
// the reason would repeat the title, the title stands alone.
void CheckProfileFailureNotices()
{
    using namespace dash::profile_creation;
    using xodk::live::ConsoleCredentials;
    using xodk::live::Result;
    const Request requests[] = {Request::REGISTRATION_REQUEST, Request::RECOVERY_KEY_REQUEST, Request::CONSOLE_REGISTRATION,
                                Request::RECOVERY_REGISTRATION, Request::CREATION,             Request::RECOVERY};
    RequestFacts facts;
    facts.serviceCode = 0x80154099;
    facts.detailCode = 0x80151905;
    facts.ticketServerError = 6;
    facts.description = "words of the SDK";
    facts.console.credentials = ConsoleCredentials::DEVELOPMENT_KIT;
    // Every value a result can have, the ones Live may gain later among them.
    bool allTold = true;
    std::string untold;
    int leftOver = 0;
    for (int value = 0; value < 64; value++) {
        for (Request request : requests) {
            Outcome outcome = FindOutcome(request, static_cast<Result>(value));
            if (IsInformation(outcome))
                continue;
            Notice notice = ComposeNotice(request, outcome, facts, "Test Pilot");
            std::string log = FormatFailureLog(request, outcome, facts, "Test Pilot");
            // A reason that is the title's own words is said by the title alone.
            bool titleSaysIt = notice.detail.empty() && DescribeFailure(request, outcome, facts, "Test Pilot") == notice.title;
            bool told = !notice.title.empty() && notice.title != "FAILED" && notice.title != "REQUEST FAILED" &&
                        (outcome == Outcome::CANCELLED || titleSaysIt ||
                         (!notice.detail.empty() && notice.detail != "FAILED" && notice.detail != "REQUEST FAILED")) &&
                        log.find(GetStepName(request)) != std::string::npos && log.find("words of the SDK") != std::string::npos;
            if (outcome == Outcome::FAILED) {
                leftOver++;
                told = told && notice.detail == "FAILED: WORDS OF THE SDK";
            }
            if (!told)
                untold += std::to_string(value) + " ";
            allTold = allTold && told;
        }
    }
    Check("every result of Live has a notice that says what failed and why", allTold ? std::string("all") : untold, "all");
    Check("the results the dash has no words for are told in Live's", leftOver > 0);
    Check("a success, a running request and the results that were named map to no left-over",
          FindOutcome(Request::CREATION, Result::SUCCESS) == Outcome::CREATED &&
              FindOutcome(Request::CREATION, Result::NO_FREE_SLOT) == Outcome::NO_FREE_SLOT &&
              FindOutcome(Request::CONSOLE_REGISTRATION, Result::NO_CONSOLE_CREDENTIALS) == Outcome::NO_CONSOLE_CREDENTIALS &&
              FindOutcome(Request::CONSOLE_REGISTRATION, Result::FIELD_REFUSED) == Outcome::FIELD_REFUSED &&
              FindOutcome(Request::CONSOLE_REGISTRATION, Result::INVALID_ARGUMENT) == Outcome::FAILED);

    auto DescribeNotice = [&facts](Request request, Outcome outcome) {
        Notice notice = ComposeNotice(request, outcome, facts, "Test Pilot");
        return notice.title + " | " + notice.detail;
    };
    Check("each step's failure has a title of its own",
          std::string(GetFailureTitle(Request::REGISTRATION_REQUEST)) + ", " + GetFailureTitle(Request::RECOVERY_KEY_REQUEST) + ", " +
              GetFailureTitle(Request::CONSOLE_REGISTRATION) + ", " + GetFailureTitle(Request::RECOVERY_REGISTRATION) + ", " +
              GetFailureTitle(Request::CREATION) + ", " + GetFailureTitle(Request::RECOVERY),
          "REGISTRATION REQUEST FAILED, RECOVERY KEY REQUEST FAILED, CONSOLE REGISTRATION FAILED, CONSOLE REGISTRATION FAILED, PROFILE NOT CREATED, "
          "PROFILE NOT RECOVERED");
    Check("a refused key under the step's title", DescribeNotice(Request::CONSOLE_REGISTRATION, Outcome::KEY_REFUSED),
          "CONSOLE REGISTRATION FAILED | REGISTRATION KEY NOT VALID");
    Check("an account that was not stored, with its advice", DescribeNotice(Request::CREATION, Outcome::STORAGE_FAILED),
          "PROFILE NOT CREATED | PROFILE NOT STORED\nRECOVER IT");
    Check("a service the dash has no address for", DescribeNotice(Request::REGISTRATION_REQUEST, Outcome::NO_SERVICE_ADDRESS),
          "REGISTRATION REQUEST FAILED | REGISTRATION UNAVAILABLE");
    Check("a console registration the service refused is said once, by the title",
          DescribeNotice(Request::CONSOLE_REGISTRATION, Outcome::CONSOLE_NOT_REGISTERED), "CONSOLE REGISTRATION FAILED | ");
    Check("and so is a recovery's registration", DescribeNotice(Request::RECOVERY_REGISTRATION, Outcome::CONSOLE_NOT_REGISTERED),
          "CONSOLE REGISTRATION FAILED | ");
    Check("under another step's title it is the reason", DescribeNotice(Request::CREATION, Outcome::CONSOLE_NOT_REGISTERED),
          "PROFILE NOT CREATED | CONSOLE REGISTRATION FAILED");
    Check("for a recovery too", DescribeNotice(Request::RECOVERY, Outcome::CONSOLE_NOT_REGISTERED), "PROFILE NOT RECOVERED | CONSOLE REGISTRATION FAILED");
    Check("a result without words of the dash's is told in Live's, without codes", DescribeNotice(Request::CONSOLE_REGISTRATION, Outcome::FAILED),
          "CONSOLE REGISTRATION FAILED | FAILED: WORDS OF THE SDK");
    Check("and so is a profile request's", DescribeNotice(Request::RECOVERY, Outcome::FAILED), "PROFILE NOT RECOVERED | FAILED: WORDS OF THE SDK");
    Check("the codes are a line for the debug output", DescribeCodes(Request::RECOVERY, facts), "STATUS 0 CODE 0x80154099 DETAIL 0x80151905 KDC 6");
    Check("a cancelled request is told as that alone", DescribeNotice(Request::CREATION, Outcome::CANCELLED), "CANCELLED | ");
    Check("a success keeps its own words and advice", DescribeNotice(Request::RECOVERY_KEY_REQUEST, Outcome::SENT),
          "RECOVERY KEY SENT TO TEST PILOT EMAIL | VALID 15 MINUTES");

    // A console without credentials: the precise case.
    struct ConsoleCase {
        ConsoleCredentials credentials;
        const char *text;
    };
    const ConsoleCase consoleCases[] = {
        {ConsoleCredentials::DEVELOPMENT_KIT, "DEVELOPMENT KIT: CANNOT REGISTER"},
        {ConsoleCredentials::SERIAL_NUMBER_UNREADABLE, "CONSOLE SERIAL NOT READABLE"},
        {ConsoleCredentials::SERIAL_NUMBER_NOT_DIGITS, "CONSOLE SERIAL IS NOT 12 DIGITS"},
        {ConsoleCredentials::ONLINE_KEY_UNREADABLE, "ONLINE KEY NOT READABLE"},
        {ConsoleCredentials::EEPROM_UNREADABLE, "EEPROM READ FAILED (0xC0000001)"},
        {ConsoleCredentials::OK, "CONSOLE HAS NO CREDENTIALS"},
    };
    facts.console.kernelStatus = 0xC0000001;
    for (const ConsoleCase &consoleCase : consoleCases) {
        facts.console.credentials = consoleCase.credentials;
        Check(std::string("a console without credentials: ") + consoleCase.text, DescribeNotice(Request::CONSOLE_REGISTRATION, Outcome::NO_CONSOLE_CREDENTIALS),
              std::string("CONSOLE REGISTRATION FAILED | ") + consoleCase.text);
    }

    // The activity log's line: the step, Live's words and what the screen said; nothing typed but the gamertag.
    facts.console.credentials = ConsoleCredentials::SERIAL_NUMBER_NOT_DIGITS;
    Check("a failed console registration in the log", FormatFailureLog(Request::CONSOLE_REGISTRATION, Outcome::NO_CONSOLE_CREDENTIALS, facts, ""),
          "Xbox Live console registration failed: words of the SDK (CONSOLE SERIAL IS NOT 12 DIGITS)");
    Check("a failed creation in the log", FormatFailureLog(Request::CREATION, Outcome::SERVICE_REFUSED, facts, "Test Pilot"),
          "Xbox Live profile creation of Test Pilot failed: words of the SDK (SERVICE REFUSED (0x80154099))");
    Check("the other steps' names", std::string(GetStepName(Request::REGISTRATION_REQUEST)) + ", " + GetStepName(Request::RECOVERY_KEY_REQUEST) + ", " +
                                        GetStepName(Request::RECOVERY_REGISTRATION) + ", " + GetStepName(Request::RECOVERY),
          "registration request, recovery key request, console registration, profile recovery");
    Check("a cancelled step in the log", FormatFailureLog(Request::RECOVERY, Outcome::CANCELLED, facts, "Test Pilot").find(
                                             "Xbox Live profile recovery of Test Pilot cancelled: ") == 0);
    bool noKey = true;
    for (Request request : requests) {
        for (int value = 0; value < 64; value++) {
            Outcome outcome = FindOutcome(request, static_cast<Result>(value));
            std::string log = FormatFailureLog(request, outcome, facts, "Test Pilot");
            noKey = noKey && log.find('@') == std::string::npos && log.find("----") == std::string::npos && log.size() < 220;
        }
    }
    Check("no log line has room for a key or an address: the facts hold none", noKey);
}

// A font of 8 units a character, in the place of the screen's.
float MeasureEightUnitsACharacter(std::string_view text)
{
    return 8.0f * static_cast<float>(text.size());
}

// A translator that knows every fixed word of a request for a registration's ending.
std::string_view TranslateToTestWords(std::string_view english)
{
    using namespace dash::profile_creation;
    static const std::map<std::string_view, std::string_view> WORDS = {
        {KEY_SENT_PATTERN, "CLAVE ENVIADA A %s"},     {KEY_SENT_AGAIN_TEXT, "CLAVE NUEVA"}, {KEY_AFTER_APPROVAL_TEXT, "TRAS APROBAR"},
        {COME_BACK_TEXT, "VUELVA CON LA CLAVE"},      {TOO_SOON_PATTERN, "ESPERE %s S"},     {TOO_SOON_TEXT, "DEMASIADO PRONTO"},
    };
    auto found = WORDS.find(english);
    return found == WORDS.end() ? english : found->second;
}

// What the service says of a request for a registration, as the REQUEST REGISTRATION page ends: a key that was
// sent names the address, a key sent again says the earlier one is revoked, a request that came too soon names the
// wait, and a service that says nothing, or that it waits for approval, reads as before.
void CheckRegistrationRequestOutcomes()
{
    using namespace dash::profile_creation;
    using xodk::live::RegistrationOutcome;
    using xodk::live::Result;
    const Request asked = Request::REGISTRATION_REQUEST;
    // The mapping.
    Check("a key that was sent", FindOutcome(asked, Result::SUCCESS, RegistrationOutcome::KEY_SENT) == Outcome::KEY_SENT);
    Check("a key that was sent again", FindOutcome(asked, Result::SUCCESS, RegistrationOutcome::KEY_SENT_AGAIN) == Outcome::KEY_SENT_AGAIN);
    Check("a request that waits for approval reads as a service that says nothing",
          FindOutcome(asked, Result::SUCCESS, RegistrationOutcome::WAITING_FOR_APPROVAL) == Outcome::SENT &&
              FindOutcome(asked, Result::SUCCESS, RegistrationOutcome::UNKNOWN) == Outcome::SENT && FindOutcome(asked, Result::SUCCESS) == Outcome::SENT);
    Check("a request that came too soon", FindOutcome(asked, Result::THROTTLED, RegistrationOutcome::TOO_SOON) == Outcome::TOO_SOON);
    Check("too many requests stay what they were", FindOutcome(asked, Result::THROTTLED, RegistrationOutcome::UNKNOWN) == Outcome::THROTTLED &&
                                                       FindOutcome(asked, Result::THROTTLED) == Outcome::THROTTLED);
    Check("an outcome that does not go with the result changes nothing",
          FindOutcome(asked, Result::SUCCESS, RegistrationOutcome::TOO_SOON) == Outcome::SENT &&
              FindOutcome(asked, Result::THROTTLED, RegistrationOutcome::KEY_SENT) == Outcome::THROTTLED &&
              FindOutcome(asked, Result::TIMED_OUT, RegistrationOutcome::KEY_SENT) == Outcome::TIMED_OUT &&
              FindOutcome(asked, Result::FIELD_REFUSED, RegistrationOutcome::KEY_SENT_AGAIN) == Outcome::FIELD_REFUSED);
    Check("the other requests have no such outcome",
          FindOutcome(Request::RECOVERY_KEY_REQUEST, Result::SUCCESS, RegistrationOutcome::KEY_SENT) == Outcome::SENT &&
              FindOutcome(Request::CONSOLE_REGISTRATION, Result::SUCCESS, RegistrationOutcome::KEY_SENT_AGAIN) == Outcome::REGISTERED &&
              FindOutcome(Request::RECOVERY_KEY_REQUEST, Result::THROTTLED, RegistrationOutcome::TOO_SOON) == Outcome::THROTTLED);
    Check("a sent key is information and a request that came too soon is not",
          IsInformation(Outcome::KEY_SENT) && IsInformation(Outcome::KEY_SENT_AGAIN) && !IsInformation(Outcome::TOO_SOON));

    // The notices. The title has 376 units for a line at a screen 640 wide (a dialog 400 wide less its margins).
    auto show = [](const Notice &notice) {
        return notice.title + " | " + notice.detail + (notice.keepsCase ? " | as written" : " | in capitals");
    };
    RequestFacts facts;
    facts.description = "words of the SDK";
    facts.email = "person@example.com";
    facts.lineWidth = 376;
    facts.measure = MeasureEightUnitsACharacter;
    Check("a key that was sent names the address as typed", show(ComposeNotice(asked, Outcome::KEY_SENT, facts, "")),
          "REGISTRATION KEY SENT TO person@example.com | COME BACK HERE WITH THE KEY | as written");
    Check("a key that was sent again", show(ComposeNotice(asked, Outcome::KEY_SENT_AGAIN, facts, "")),
          "NEW KEY SENT AND OLD KEY REVOKED | COME BACK HERE WITH THE KEY | in capitals");
    Check("a request that waits for approval", show(ComposeNotice(asked, Outcome::SENT, facts, "")),
          "REQUEST SENT | KEY WILL BE E-MAILED AFTER APPROVAL\nCOME BACK HERE WITH THE KEY | in capitals");
    facts.retrySeconds = 42;
    Check("a request that came too soon names the wait", show(ComposeNotice(asked, Outcome::TOO_SOON, facts, "")),
          "REGISTRATION REQUEST FAILED | REQUEST TOO SOON - WAIT 42S | in capitals");
    facts.retrySeconds = 3600;
    Check("the longest wait", ComposeNotice(asked, Outcome::TOO_SOON, facts, "").detail, "REQUEST TOO SOON - WAIT 3600S");
    facts.retrySeconds = 1;
    Check("the shortest wait", ComposeNotice(asked, Outcome::TOO_SOON, facts, "").detail, "REQUEST TOO SOON - WAIT 1S");
    facts.retrySeconds = 0;
    Check("a request that came too soon without a wait", show(ComposeNotice(asked, Outcome::TOO_SOON, facts, "")),
          "REGISTRATION REQUEST FAILED | REQUEST TOO SOON | in capitals");
    Check("too many requests keep their words", show(ComposeNotice(asked, Outcome::THROTTLED, facts, "")),
          "REGISTRATION REQUEST FAILED | TOO MANY REQUESTS, TRY LATER | in capitals");

    // A long address at 640 wide: 47 characters of 8 units fit the line, 25 of them the words before the address.
    facts.email = "a.very.long.name.of.a.person@mail.example.org";
    Notice longNotice = ComposeNotice(asked, Outcome::KEY_SENT, facts, "");
    Check("a long address is shortened to the title's line", longNotice.title, "REGISTRATION KEY SENT TO a.very.long.name.of...");
    Check("and the line fits", MeasureEightUnitsACharacter(longNotice.title) <= 376 && longNotice.keepsCase);
    facts.email = "exactly.22@example.org";
    Check("an address that just fits stays whole", ComposeNotice(asked, Outcome::KEY_SENT, facts, "").title,
          "REGISTRATION KEY SENT TO exactly.22@example.org");
    facts.email = "exactly.23x@example.org";
    Check("one character more is cut", ComposeNotice(asked, Outcome::KEY_SENT, facts, "").title, "REGISTRATION KEY SENT TO exactly.23x@example...");
    Check("the pattern by itself", FormatKeySent(KEY_SENT_PATTERN, "person@example.com", 376, MeasureEightUnitsACharacter),
          "REGISTRATION KEY SENT TO person@example.com");
    Check("a line with room for one character of the address", FormatKeySent(KEY_SENT_PATTERN, "person@example.com", 8 * 28, MeasureEightUnitsACharacter),
          "REGISTRATION KEY SENT TO p..");
    Check("a line with room for none keeps the address whole: the dialog takes more lines",
          FormatKeySent(KEY_SENT_PATTERN, "person@example.com", 8 * 27, MeasureEightUnitsACharacter), "REGISTRATION KEY SENT TO person@example.com");
    Check("without a measure the address is whole",
          FormatKeySent(KEY_SENT_PATTERN, std::string(100, 'a') + "@example.com", 376, nullptr).size() == 25 + 112);
    Check("a UTF-8 character is cut whole", FormatKeySent("TO %s", "ab\xC3\xA9\xC3\xA9\xC3\xA9@example.com", 8 * 9, MeasureEightUnitsACharacter),
          "TO ab\xC3\xA9..");
    facts.email = {};
    Check("a sent key without an address still says so", show(ComposeNotice(asked, Outcome::KEY_SENT, facts, "")),
          "REGISTRATION KEY SENT | COME BACK HERE WITH THE KEY | in capitals");

    // The translator is asked for every fixed word, and the address and the seconds go where its patterns say.
    facts.email = "person@example.com";
    facts.translate = TranslateToTestWords;
    facts.retrySeconds = 42;
    Check("a translated sent key", show(ComposeNotice(asked, Outcome::KEY_SENT, facts, "")),
          "CLAVE ENVIADA A person@example.com | VUELVA CON LA CLAVE | as written");
    Check("a translated key sent again", show(ComposeNotice(asked, Outcome::KEY_SENT_AGAIN, facts, "")), "CLAVE NUEVA | VUELVA CON LA CLAVE | in capitals");
    Check("a translated request that waits for approval", ComposeNotice(asked, Outcome::SENT, facts, "").detail, "TRAS APROBAR\nVUELVA CON LA CLAVE");
    Check("a translated wait", ComposeNotice(asked, Outcome::TOO_SOON, facts, "").detail, "ESPERE 42 S");
    facts.retrySeconds = 0;
    Check("a translated request that came too soon without a wait", ComposeNotice(asked, Outcome::TOO_SOON, facts, "").detail, "DEMASIADO PRONTO");
    facts.translate = nullptr;

    // The activity log says the outcome in the screen's words and never the address.
    Check("a sent key in the log", FormatSuccessLog(asked, Outcome::KEY_SENT, ""), "Xbox Live registration: REGISTRATION KEY SENT");
    Check("a key sent again in the log", FormatSuccessLog(asked, Outcome::KEY_SENT_AGAIN, ""),
          "Xbox Live registration: NEW KEY SENT AND OLD KEY REVOKED");
    Check("a request that waits for approval in the log", FormatSuccessLog(asked, Outcome::SENT, ""), "Xbox Live registration: REQUEST SENT");
    Check("a recovery key's request in the log", FormatSuccessLog(Request::RECOVERY_KEY_REQUEST, Outcome::SENT, "Test Pilot"),
          "Xbox Live profile Test Pilot: RECOVERY KEY SENT TO TEST PILOT EMAIL");
    facts.retrySeconds = 42;
    Check("a request that came too soon in the log", FormatFailureLog(asked, Outcome::TOO_SOON, facts, ""),
          "Xbox Live registration request failed: words of the SDK (REQUEST TOO SOON - WAIT 42S)");
    bool noAddress = true;
    for (Outcome outcome : {Outcome::SENT, Outcome::KEY_SENT, Outcome::KEY_SENT_AGAIN, Outcome::TOO_SOON, Outcome::THROTTLED}) {
        std::string line = IsInformation(outcome) ? FormatSuccessLog(asked, outcome, "") : FormatFailureLog(asked, outcome, facts, "");
        noAddress = noAddress && line.find('@') == std::string::npos && line.find("person") == std::string::npos;
    }
    Check("no log line of a request for a registration names the address", noAddress);
}

// How a request's end reads, by the request: its success, the sealed interface's refusals, the accounts service's
// codes from one table, and the ends every request shares.
void CheckProfileCreationOutcomes()
{
    using namespace dash::profile_creation;
    auto Describe = [](Request request, Outcome outcome, uint32_t code = 0) {
        return std::string(IsInformation(outcome) ? "information: " : "failure: ") + DescribeOutcome(request, outcome, code, "Test Pilot") + " | " +
               DescribeAdvice(request, outcome);
    };
    Check("each request's success", GetSuccess(Request::REGISTRATION_REQUEST) == Outcome::SENT && GetSuccess(Request::RECOVERY_KEY_REQUEST) == Outcome::SENT &&
                                        GetSuccess(Request::CONSOLE_REGISTRATION) == Outcome::REGISTERED &&
                                        GetSuccess(Request::RECOVERY_REGISTRATION) == Outcome::REGISTERED &&
                                        GetSuccess(Request::CREATION) == Outcome::CREATED && GetSuccess(Request::RECOVERY) == Outcome::RECOVERED);
    Check("a registration that was requested", Describe(Request::REGISTRATION_REQUEST, Outcome::SENT),
          "information: REQUEST SENT | KEY WILL BE E-MAILED AFTER APPROVAL\nCOME BACK HERE WITH THE KEY");
    Check("a recovery key that was asked for", Describe(Request::RECOVERY_KEY_REQUEST, Outcome::SENT),
          "information: RECOVERY KEY SENT TO TEST PILOT EMAIL | VALID 15 MINUTES");
    Check("a registered console is information (the flow goes on, with no notice)", Describe(Request::CONSOLE_REGISTRATION, Outcome::REGISTERED),
          "information: CONSOLE REGISTERED | ");
    Check("a created profile", Describe(Request::CREATION, Outcome::CREATED), "information: PROFILE TEST PILOT CREATED | ");
    Check("a recovered profile", Describe(Request::RECOVERY, Outcome::RECOVERED), "information: PROFILE TEST PILOT RECOVERED | ");
    // The sealed interface's refusals.
    Check("a registration key the service does not take", Describe(Request::CONSOLE_REGISTRATION, Outcome::KEY_REFUSED),
          "failure: REGISTRATION KEY NOT VALID | ");
    Check("a recovery key the service does not take", Describe(Request::RECOVERY_REGISTRATION, Outcome::KEY_REFUSED), "failure: WRONG RECOVERY KEY | ");
    Check("a console whose keys the service refuses", Describe(Request::CONSOLE_REGISTRATION, Outcome::CONSOLE_KEYS_REFUSED),
          "failure: CONSOLE REFUSED BY THE SERVICE | ");
    for (Request request : {Request::REGISTRATION_REQUEST, Request::RECOVERY_KEY_REQUEST, Request::CONSOLE_REGISTRATION, Request::RECOVERY_REGISTRATION})
        Check("too many requests", Describe(request, Outcome::THROTTLED), "failure: TOO MANY REQUESTS, TRY LATER | ");
    Check("an address the service finds malformed", Describe(Request::REGISTRATION_REQUEST, Outcome::FIELD_REFUSED), "failure: E-MAIL NOT VALID | ");
    Check("a gamertag the service finds malformed", Describe(Request::RECOVERY_KEY_REQUEST, Outcome::FIELD_REFUSED), "failure: GAMERTAG NOT VALID | ");
    Check("another field the service finds malformed", Describe(Request::CONSOLE_REGISTRATION, Outcome::FIELD_REFUSED), "failure: REQUEST NOT VALID | ");
    Check("another status of a sealed request", Describe(Request::REGISTRATION_REQUEST, Outcome::SERVICE_REFUSED, 500),
          "failure: SERVICE REFUSED (HTTP 500) | ");
    Check("a console the service does not know", Describe(Request::CREATION, Outcome::CONSOLE_NOT_REGISTERED),
          "failure: CONSOLE REGISTRATION FAILED | ");
    for (Request request : {Request::CREATION, Request::RECOVERY}) {
        Check("a console clock the service refuses", FindOutcome(request, xodk::live::Result::CLOCK_SKEW) == Outcome::CLOCK_SKEW &&
                                                         Describe(request, Outcome::CLOCK_SKEW) == "failure: CONSOLE CLOCK WRONG | SET THE DATE AND TIME");
        RequestFacts clockFacts;
        clockFacts.ticketServerError = 37;
        clockFacts.description = "the service refuses the console's date and time";
        Notice notice = ComposeNotice(request, Outcome::CLOCK_SKEW, clockFacts, "");
        Check("its notice names the step and says what to do",
              notice.title == GetFailureTitle(request) && notice.detail == "CONSOLE CLOCK WRONG\nSET THE DATE AND TIME");
        std::string line = FormatFailureLog(request, Outcome::CLOCK_SKEW, clockFacts, "");
        Check("its line in the activity log",
              line.find("failed: the service refuses the console's date and time (CONSOLE CLOCK WRONG)") != std::string::npos);
    }
    // The accounts service's codes.
    auto refused = [&Describe](Request request, uint32_t code) {
        return Describe(request, Outcome::SERVICE_REFUSED, code);
    };
    Check("a gamertag that is taken", refused(Request::CREATION, 0x80154012), "failure: GAMERTAG TAKEN | ");
    Check("a gamertag that is not allowed", refused(Request::CREATION, 0x80154011), "failure: GAMERTAG NOT ALLOWED | ");
    Check("an e-mail address the service refuses", refused(Request::CREATION, 0x80154014), "failure: E-MAIL NOT VALID | ");
    Check("a key that is not known", refused(Request::CREATION, 0x80154020), "failure: REGISTRATION KEY NOT VALID | ");
    Check("a key that was used", refused(Request::CREATION, 0x80154021), "failure: REGISTRATION KEY ALREADY USED | ");
    Check("a key that has expired", refused(Request::CREATION, 0x80154023), "failure: REGISTRATION KEY EXPIRED | ");
    Check("too many requests at the accounts service", refused(Request::CREATION, 0x80154031), "failure: TOO MANY REQUESTS, TRY LATER | ");
    Check("a request the service could not read", refused(Request::CREATION, 0x80154010), "failure: REQUEST NOT READABLE | ");
    Check("an account the service could not store", refused(Request::CREATION, 0x80154013),
          "failure: SERVICE ERROR - TRY LATER | ");
    Check("a wrong recovery key at the recovery", refused(Request::RECOVERY, 0x80154032), "failure: WRONG RECOVERY KEY | ");
    Check("an expired recovery key", refused(Request::RECOVERY, 0x80154033), "failure: RECOVERY KEY EXPIRED | ");
    Check("a gamertag unknown to a service that says so with a code of its own", refused(Request::RECOVERY, 0x80154002),
          "failure: UNKNOWN GAMERTAG | ");
    Check("a wrong recovery key at a service that keeps the original's code", refused(Request::RECOVERY, 0x80151009), "failure: WRONG RECOVERY KEY | ");
    Check("the codes of the removed in-association forms are no longer special", refused(Request::CREATION, 0x80154022) ==
                                                                                     "failure: SERVICE REFUSED (0x80154022) | " &&
                                                                                     refused(Request::RECOVERY, 0x80154030) ==
                                                                                         "failure: SERVICE REFUSED (0x80154030) | ");
    Check("a code that is not in the table, in hex", refused(Request::CREATION, 0x8015ABCD), "failure: SERVICE REFUSED (0x8015ABCD) | ");
    // The ends every request shares.
    Check("a full console", Describe(Request::CREATION, Outcome::NO_FREE_SLOT), "failure: NO FREE PROFILE SLOT | ");
    Check("no network", Describe(Request::REGISTRATION_REQUEST, Outcome::NO_NETWORK), "failure: NO NETWORK | ");
    Check("a service that does not answer", Describe(Request::CONSOLE_REGISTRATION, Outcome::SERVICE_UNREACHABLE), "failure: SERVICE NOT REACHABLE | ");
    Check("a service that takes too long", Describe(Request::CREATION, Outcome::TIMED_OUT), "failure: TIMED OUT | ");
    Check("an account the console could not store is at the service", Describe(Request::CREATION, Outcome::STORAGE_FAILED),
          "failure: PROFILE NOT STORED | RECOVER IT");
    Check("a sign-in under way", Describe(Request::CREATION, Outcome::BUSY), "failure: LOGIN UNDER WAY | ");
    Check("a cancelled request", Describe(Request::CONSOLE_REGISTRATION, Outcome::CANCELLED), "failure: CANCELLED | ");
    Check("a reply that was not understood", Describe(Request::CREATION, Outcome::INVALID_REPLY), "failure: SERVICE REPLY NOT UNDERSTOOD | ");
    Check("anything else has no words of its own here", Describe(Request::CREATION, Outcome::FAILED), "failure: FAILED | ");
}

const char *NameStep(dash::profile_recovery::Step step)
{
    using dash::profile_recovery::Step;
    switch (step) {
    case Step::ASK_KEY:
        return "ask key";
    case Step::SEND_PAGE:
        return "send page";
    case Step::SENDING_KEY:
        return "sending key";
    case Step::RECOVER_PAGE:
        return "recover page";
    case Step::REGISTERING:
        return "registering";
    case Step::RECOVERING:
        return "recovering";
    case Step::DONE:
        return "done";
    }
    return "";
}

// What happens at one step of RECOVER: an answer of the person, or the service's reply.
struct RecoveryMove {
    dash::profile_creation::Answer answer = dash::profile_creation::Answer::ACCEPTED;
    dash::profile_recovery::Reply reply = dash::profile_recovery::Reply::NONE;
};

// The steps RECOVER goes through for a run of moves, from the first question.
std::string WalkRecovery(std::initializer_list<RecoveryMove> moves, bool ownService = true)
{
    dash::profile_recovery::Step step = dash::profile_recovery::GetFirstStep(ownService);
    std::string walked = NameStep(step);
    for (const RecoveryMove &move : moves) {
        step = dash::profile_recovery::GetNextStep(step, move.answer, move.reply, ownService);
        walked += std::string(" > ") + NameStep(step);
    }
    return walked;
}

// RECOVER's two pages: without a key the service is asked to send one and the page with the key follows; with one
// the console is registered with the gamertag and the key as soon as RECOVER is pressed, then the profile recovered.
// A wrong key stays on that page, an expired one leads to sending a new one.
void CheckProfileRecoverySteps()
{
    using namespace dash::profile_recovery;
    using dash::profile_creation::Answer;
    using dash::profile_creation::Outcome;
    using dash::profile_creation::Request;
    const RecoveryMove yes{Answer::ACCEPTED};
    const RecoveryMove no{Answer::DECLINED};
    const RecoveryMove back{Answer::BACK};
    const RecoveryMove sent{Answer::ACCEPTED, Reply::KEY_SENT};
    const RecoveryMove registered{Answer::ACCEPTED, Reply::REGISTERED};
    const RecoveryMove recovered{Answer::ACCEPTED, Reply::RECOVERED};
    const RecoveryMove wrong{Answer::ACCEPTED, Reply::WRONG_KEY};
    const RecoveryMove expired{Answer::ACCEPTED, Reply::KEY_EXPIRED};
    const RecoveryMove other{Answer::ACCEPTED, Reply::OTHER};
    Check("no key: a key is sent, then the page with the key, the registration and the recovery", WalkRecovery({no, yes, sent, yes, registered, recovered}),
          "ask key > send page > sending key > recover page > registering > recovering > done");
    Check("a key: one page, the console's registration, then the recovery", WalkRecovery({yes, yes, registered, recovered}),
          "ask key > recover page > registering > recovering > done");
    Check("B on the first question leaves RECOVER", WalkRecovery({back}), "ask key > done");
    Check("B on either page goes back to the first question", WalkRecovery({no, back, yes, back}),
          "ask key > send page > ask key > recover page > ask key");
    Check("a key that could not be asked for goes back to its page", WalkRecovery({no, yes, other}), "ask key > send page > sending key > send page");
    Check("a wrong key at the registration goes back to the page with the key: no recovery", WalkRecovery({yes, yes, wrong, yes, registered}),
          "ask key > recover page > registering > recover page > registering > recovering");
    Check("any other end of the registration goes back to that page", WalkRecovery({yes, yes, other}), "ask key > recover page > registering > recover page");
    Check("a key the accounts service finds expired leads to sending a new one", WalkRecovery({yes, yes, registered, expired, yes, sent}),
          "ask key > recover page > registering > recovering > send page > sending key > recover page");
    Check("any other end of the recovery goes back to the page with the key", WalkRecovery({yes, yes, registered, other}),
          "ask key > recover page > registering > recovering > recover page");
    Check("the steps' requests", GetStepRequest(Step::SENDING_KEY) == Request::RECOVERY_KEY_REQUEST &&
                                     GetStepRequest(Step::REGISTERING) == Request::RECOVERY_REGISTRATION &&
                                     GetStepRequest(Step::RECOVERING) == Request::RECOVERY);

    Check("the replies by outcome", ClassifyReply(Outcome::SENT, 0) == Reply::KEY_SENT && ClassifyReply(Outcome::REGISTERED, 0) == Reply::REGISTERED &&
                                        ClassifyReply(Outcome::RECOVERED, 0) == Reply::RECOVERED && ClassifyReply(Outcome::KEY_REFUSED, 0) == Reply::WRONG_KEY);
    Check("the replies by the accounts service's codes", ClassifyReply(Outcome::SERVICE_REFUSED, 0x80154032) == Reply::WRONG_KEY &&
                                                             ClassifyReply(Outcome::SERVICE_REFUSED, 0x80154033) == Reply::KEY_EXPIRED &&
                                                             ClassifyReply(Outcome::SERVICE_REFUSED, 0x80154031) == Reply::OTHER);
    Check("a code counts only with a refusal of the service, and a throttled or failed request is no reply of the flow",
          ClassifyReply(Outcome::TIMED_OUT, 0x80154033) == Reply::OTHER && ClassifyReply(Outcome::THROTTLED, 0) == Reply::OTHER &&
              ClassifyReply(Outcome::CONSOLE_NOT_REGISTERED, 0) == Reply::OTHER);
    for (const char *good : {"0123-4567-8901-2345", "9999999999999999", "0123 4567 8901 2345"})
        Check(std::string("a recovery key: ") + good, IsKeyAllowed(good));
    for (const char *bad : {"", "0123456789", "0123-4567-8901-234", "0123-4567-8901-23456", "0123-4567-8901-234a", "0123_4567_8901_2345"})
        Check(std::string("not a recovery key: \"") + bad + "\"", !IsKeyAllowed(bad));
    // A service without a registration interface: one page, one request.
    Check("another service's RECOVER opens the page with the key and asks for the profile", WalkRecovery({yes, recovered}, false),
          "recover page > recovering > done");
    Check("its page's B leaves", WalkRecovery({back}, false), "recover page > done");
    Check("a wrong key, an expired one and any other end go back to its page",
          WalkRecovery({yes, wrong}, false) + " | " + WalkRecovery({yes, expired}, false) + " | " + WalkRecovery({yes, other}, false),
          "recover page > recovering > recover page | recover page > recovering > recover page | recover page > recovering > recover page");
    Check("a service's own code for a wrong key is one", ClassifyReply(Outcome::SERVICE_REFUSED, 0x80151009) == Reply::WRONG_KEY);
    // One key for every service: a card number's form, sent as its digits.
    using dash::profile_recovery::FormatSentKey;
    using dash::profile_recovery::IsKeySentWithDashes;
    Check("the key's pattern is a card number's, and the field takes as many characters as it has",
          std::string(KEY_PATTERN) == "____-____-____-____" && dash::profile_recovery::KEY_LENGTH == std::string(KEY_PATTERN).size() &&
              KEY_DIGITS == 16);
    Check("the key's hint", dash::profile_creation::GetFieldHint(dash::profile_creation::FieldKind::RECOVERY_KEY), "16 DIGITS, AS THE SERVICE GAVE IT");
    Check("no service gets the dashes: the one with a registration interface never, the others by one switch",
          !IsKeySentWithDashes(true) && IsKeySentWithDashes(false) == dash::profile_recovery::OTHER_SERVICE_KEY_SENT_WITH_DASHES &&
              !dash::profile_recovery::OTHER_SERVICE_KEY_SENT_WITH_DASHES);
    Check("the key travels as its digits alone", FormatSentKey(false, "1234-5678-9012-3456"), "1234567890123456");
    Check("the other form, for a service that wants the dashes", FormatSentKey(true, "1234567890123456"), "1234-5678-9012-3456");
    Check("the node's code for a wrong key, which it also gives an unknown gamertag, reads as a wrong key",
          dash::profile_creation::DescribeOutcome(Request::RECOVERY, Outcome::SERVICE_REFUSED, 0x80154032, "") == "WRONG RECOVERY KEY" &&
              ClassifyReply(Outcome::SERVICE_REFUSED, 0x80154032) == Reply::WRONG_KEY);
    Check("a service that does not offer the accounts service", dash::profile_recovery::DescribeNotOffered("Xb Live"), "RECOVER NOT OFFERED BY XB LIVE");
    Check("the pages' titles and buttons", std::string(SEND_TITLE) + " / " + SEND_BUTTON + " / " + RECOVER_TITLE + " / " + RECOVER_BUTTON,
          "SEND RECOVERY KEY / SEND KEY / RECOVER PROFILE / RECOVER");
}

// A list entry of the profile dialog's friends pane.
dash::live_friends::Entry MakeFriend(uint64_t id, bool online, bool requestSent, bool requestReceived)
{
    dash::live_friends::Entry entry;
    entry.id = id;
    entry.online = online;
    entry.requestSent = requestSent;
    entry.requestReceived = requestReceived;
    return entry;
}

std::string DescribeFriendRow(const dash::live_friends::Entry &entry)
{
    using namespace dash::live_friends;
    Row row = DescribeRow(entry);
    std::string text = std::string(row.status) + (row.lit ? " (lit)" : "") + ":";
    for (int index = 0; index < row.actionCount; index++)
        text += std::string(" ") + GetRowActionLabel(row.actions[static_cast<size_t>(index)]);
    return text;
}

// What a friend's row says and offers, by what the entry is: a friend, a request received, a request sent.
void CheckFriendRows()
{
    using namespace dash::live_friends;
    Check("a friend who is offline", DescribeFriendRow(MakeFriend(1, false, false, false)), "OFFLINE: MESSAGE REMOVE");
    Check("a friend who is online, in the accent", DescribeFriendRow(MakeFriend(1, true, false, false)), "ONLINE (lit): MESSAGE REMOVE");
    Entry inTitle = MakeFriend(1, true, false, false);
    inTitle.titleId = 0x4D530004;
    Check("a friend in a title: the pattern the title's name goes into", DescribeFriendRow(inTitle), "PLAYING %s (lit): MESSAGE REMOVE");
    Check("which the row says", DescribeRow(inTitle).playing && !DescribeRow(MakeFriend(1, true, false, false)).playing);
    Entry stale = MakeFriend(1, false, false, false);
    stale.titleId = 0x4D530004;
    Check("a title ID of a friend who is offline names no title", DescribeFriendRow(stale), "OFFLINE: MESSAGE REMOVE");
    Entry asking = MakeFriend(2, true, false, true);
    asking.titleId = 0x4D530004;
    Check("a request from a user in a title stays a request", DescribeFriendRow(asking), "REQUEST RECEIVED: ACCEPT DECLINE");
    Check("only a friend who is online with a title ID is in a title", IsInTitle(inTitle) && !IsInTitle(stale) && !IsInTitle(asking) &&
                                                                        !IsInTitle(MakeFriend(1, true, false, false)));
    Check("a request received", DescribeFriendRow(MakeFriend(2, false, false, true)), "REQUEST RECEIVED: ACCEPT DECLINE");
    Check("a request sent", DescribeFriendRow(MakeFriend(3, false, true, false)), "REQUEST SENT: CANCEL");
    Check("a request received from a user who is online stays a request", DescribeFriendRow(MakeFriend(2, true, false, true)),
          "REQUEST RECEIVED: ACCEPT DECLINE");
    Check("the question before a friend is removed", FormatRemoveQuestion("Test Pilot"), "REMOVE TEST PILOT?");
    Check("an empty list", std::string(NO_FRIENDS), "NO FRIENDS");
    Check("each action is a change of its own",
          GetChange(RowAction::REMOVE) == Change::REMOVE && GetChange(RowAction::ACCEPT) == Change::ACCEPT &&
              GetChange(RowAction::DECLINE) == Change::DECLINE && GetChange(RowAction::CANCEL) == Change::CANCEL);
    Check("the list holds what Live's does", MOST_FRIENDS == 100);
}

std::string DescribeFriendsAvailability(const std::vector<dash::live_services::Service> &services, int highlighted, int active, bool recordValid,
                                        const dash::live_profiles::NetworkFacts &network, bool registered = true)
{
    dash::live_friends::Availability availability =
        dash::live_friends::GetAvailability(services, highlighted, active, recordValid, registered, dash::live_profiles::GetAvailability(network));
    return availability.enabled ? "on" : "off (" + availability.reason + ")";
}

// The friends pane signs the profile in at the service that lists it, so it needs that service active and a network.
void CheckFriendsAvailability()
{
    using namespace dash::live_friends;
    const std::vector<dash::live_services::Service> services = dash::live_services::ListServices({}, false);
    const dash::live_profiles::NetworkFacts up{true, false, false, false};
    Check("a profile of the active service", DescribeFriendsAvailability(services, 3, 3, true, up), "on");
    Check("another service's, not XODK's, while it is active", DescribeFriendsAvailability(services, 2, 2, true, up), "on");
    Check("a profile of a service that is not the active one", DescribeFriendsAvailability(services, 2, 3, true, up),
          "off (ENABLE INSIGNIA TO MANAGE FRIENDS)");
    Check("Default, also while active", DescribeFriendsAvailability(services, 0, 0, true, up), "off (NO FRIENDS SERVICE ON DEFAULT)");
    Check("custom DNS servers saved", DescribeFriendsAvailability(services, 3, -1, true, up), "off (NO ACTIVE SERVICE)");
    Check("a row beyond the table", DescribeFriendsAvailability(services, 9, 9, true, up), "off (NO SERVICE)");
    Check("a record that could not be read", DescribeFriendsAvailability(services, 3, 3, false, up), "off (RECORD NOT VALID)");
    Check("no cable", DescribeFriendsAvailability(services, 3, 3, true, dash::live_profiles::NetworkFacts{true, false, true, false}), "off (NO CABLE)");
    Check("a stopped network", DescribeFriendsAvailability(services, 3, 3, true, dash::live_profiles::NetworkFacts{false, true, false, false}),
          "off (NO NETWORK)");
    Check("the service's reason comes before the network's",
          DescribeFriendsAvailability(services, 2, 3, true, dash::live_profiles::NetworkFacts{true, false, true, false}),
          "off (ENABLE INSIGNIA TO MANAGE FRIENDS)");
    Check("a console that is not registered with the service", DescribeFriendsAvailability(services, 2, 2, true, up, false),
          "off (CONSOLE NOT REGISTERED WITH INSIGNIA)");
}

const char *NameCommand(dash::live_friends::Command command)
{
    using dash::live_friends::Command;
    switch (command) {
    case Command::NONE:
        return "nothing";
    case Command::WATCH:
        return "watch";
    case Command::READ_LIST:
        return "read";
    case Command::END_SESSION:
        return "end";
    }
    return "?";
}

const char *NamePhase(dash::live_friends::Phase phase)
{
    using dash::live_friends::Phase;
    switch (phase) {
    case Phase::UNAVAILABLE:
        return "unavailable";
    case Phase::LOGGED_OUT:
        return "logged out";
    case Phase::ENTERING_PASSCODE:
        return "entering pass code";
    case Phase::LOGGING_IN:
        return "logging in";
    case Phase::LOADING:
        return "loading";
    case Phase::READY:
        return "ready";
    case Phase::FAILED:
        return "failed";
    }
    return "?";
}

std::string DescribeStep(dash::live_friends::Phase phase, xodk::live::SignInState signIn, bool listChanged = false, uint64_t loadingMilliseconds = 0)
{
    dash::live_friends::Step step = dash::live_friends::GetNextStep(phase, dash::live_friends::SessionFacts{signIn, listChanged, loadingMilliseconds});
    return std::string(NamePhase(step.phase)) + ", " + NameCommand(step.command);
}

// The dialog's sign-in from its start to the list, and its end: every phase that holds a sign-in ends it when the
// sign-in fails or is gone, and the phases without one ask nothing of Live.
void CheckFriendsSession()
{
    using namespace dash::live_friends;
    using xodk::live::SignInState;
    Check("signing in waits", DescribeStep(Phase::LOGGING_IN, SignInState::SIGNING_IN), "logging in, nothing");
    Check("signed in: the list is watched and loads", DescribeStep(Phase::LOGGING_IN, SignInState::SIGNED_IN), "loading, watch");
    Check("a sign-in that failed ends", DescribeStep(Phase::LOGGING_IN, SignInState::FAILED), "failed, end");
    Check("loading waits for the list's first change", DescribeStep(Phase::LOADING, SignInState::SIGNED_IN, false, 2999), "loading, nothing");
    Check("which shows the list", DescribeStep(Phase::LOADING, SignInState::SIGNED_IN, true, 10), "ready, read");
    Check("a list that is current already shows after the wait", DescribeStep(Phase::LOADING, SignInState::SIGNED_IN, false, LOAD_WAIT_MILLISECONDS),
          "ready, read");
    Check("the list stays while nothing changes", DescribeStep(Phase::READY, SignInState::SIGNED_IN), "ready, nothing");
    Check("and is read again at each change", DescribeStep(Phase::READY, SignInState::SIGNED_IN, true), "ready, read");
    Check("a connection Live makes again keeps the list", DescribeStep(Phase::READY, SignInState::SIGNING_IN, true), "ready, nothing");
    Check("a sign-in that ended while loading ends", DescribeStep(Phase::LOADING, SignInState::FAILED), "failed, end");
    Check("and while the list shows", DescribeStep(Phase::READY, SignInState::FAILED, true), "failed, end");
    Check("a sign-in that is gone ends too", DescribeStep(Phase::READY, SignInState::SIGNED_OUT), "failed, end");
    bool quiet = true;
    bool held = true;
    for (Phase phase : {Phase::UNAVAILABLE, Phase::LOGGED_OUT, Phase::ENTERING_PASSCODE, Phase::FAILED}) {
        for (SignInState signIn : {SignInState::SIGNED_OUT, SignInState::SIGNING_IN, SignInState::SIGNED_IN, SignInState::FAILED}) {
            Step step = GetNextStep(phase, SessionFacts{signIn, true, LOAD_WAIT_MILLISECONDS});
            quiet = quiet && step.phase == phase && step.command == Command::NONE;
        }
        held = held && !HoldsSignIn(phase);
    }
    Check("the phases without a sign-in stay and ask nothing of Live", quiet);
    Check("and have none to sign out as the dialog closes", held);
    Check("the three others have", HoldsSignIn(Phase::LOGGING_IN) && HoldsSignIn(Phase::LOADING) && HoldsSignIn(Phase::READY));
    Check("the pane's lines",
          std::string(GetPhaseLine(Phase::LOGGING_IN)) + " | " + GetPhaseLine(Phase::LOADING) + " | " + GetPhaseLine(Phase::LOGGED_OUT) + " | " +
              GetPhaseLine(Phase::ENTERING_PASSCODE) + " | " + GetPhaseLine(Phase::READY),
          "LOGGING IN... | LOADING FRIENDS... | NOT LOGGED IN | ENTER PASS CODE | ");
    Check("the pane's button", std::string(GetPaneButton(Phase::READY)) + " | " + GetPaneButton(Phase::FAILED), "ADD FRIEND | TRY AGAIN");
    Check("no button while it waits or cannot be used",
          GetPaneButton(Phase::UNAVAILABLE) == nullptr && GetPaneButton(Phase::LOGGED_OUT) == nullptr &&
              GetPaneButton(Phase::LOGGING_IN) == nullptr && GetPaneButton(Phase::LOADING) == nullptr &&
              GetPaneButton(Phase::ENTERING_PASSCODE) == nullptr);
    Check("the line over the button", std::string(GetStatusLine(false, Change::NONE)) + " | " + GetStatusLine(false, Change::REMOVE) + " | " +
                                          GetStatusLine(true, Change::NONE) + " | " + GetStatusLine(true, Change::ACCEPT),
          " | UPDATING... | SENDING REQUEST... | SENDING REQUEST...");
}

std::string DescribeFocus(const dash::live_friends::Focus &focus)
{
    using dash::live_friends::Area;
    if (focus.area == Area::STAY)
        return "stay";
    if (focus.area == Area::LOGIN)
        return "login";
    if (focus.area == Area::PROFILE)
        return "delete";
    if (focus.area == Area::BUTTON)
        return "button";
    return "row " + std::to_string(focus.row) + " action " + std::to_string(focus.action);
}

// The toasts for what other users sent: once each, the several of one kind in one.
void CheckArrivals()
{
    using namespace dash::live_friends;
    const Arrival wingmate{7, "WingMate", false, 0, 0};
    const Arrival leader{8, "RedLeader", false, 0, 0};
    const Arrival invite{7, "WingMate", true, 100, 0x584B0001};
    const Arrival later{7, "WingMate", true, 200, 0x584B0001};
    std::vector<Arrival> seen;
    auto Describe = [&seen](const std::vector<Arrival> &waiting) {
        const std::vector<Arrival> arrived = TakeNewArrivals(seen, waiting);
        std::string text;
        for (const std::string &toast : FormatArrivals(arrived, std::vector<std::string>(arrived.size(), "Neon Alley")))
            text += toast + "|";
        return text;
    };
    Check("a friend request", Describe({wingmate}), "FRIEND REQUEST FROM WINGMATE|");
    Check("is told once", Describe({wingmate}), "");
    Check("an invitation of the same user", Describe({wingmate, invite}), "WINGMATE INVITES YOU TO PLAY NEON ALLEY|");
    Check("a second invitation of the same user", Describe({wingmate, later}), "WINGMATE INVITES YOU TO PLAY NEON ALLEY|");
    Check("one that was answered", Describe({}), "");
    Check("and is sent again is new; several of a kind are counted", Describe({wingmate, leader, invite}),
          "2 FRIEND REQUESTS|WINGMATE INVITES YOU TO PLAY NEON ALLEY|");
}

// The dialog's highlight: DELETE at the left; at the right the rows, each one's actions, and the pane's button.
void CheckFriendsFocus()
{
    using namespace dash::live_friends;
    using dash::live_profiles::Direction;
    // A request received (two actions), a request sent (one), a friend (two).
    const std::array<Entry, 3> friends{MakeFriend(10, false, false, true), MakeFriend(12, false, true, false), MakeFriend(11, true, false, false)};
    Focus focus;
    Check("the highlight starts on DELETE", DescribeFocus(focus), "delete");
    MoveFocus(focus, Direction::UP, friends, true, true);
    MoveFocus(focus, Direction::DOWN, friends, true, true);
    MoveFocus(focus, Direction::LEFT, friends, true, false);
    Check("which up and down leave it on, and left while LOG IN cannot be pressed", DescribeFocus(focus), "delete");
    MoveFocus(focus, Direction::LEFT, friends, true, true);
    Check("left goes to LOG IN", DescribeFocus(focus), "login");
    MoveFocus(focus, Direction::LEFT, friends, true, true);
    Check("where left stays", DescribeFocus(focus), "login");
    MoveFocus(focus, Direction::RIGHT, friends, true, true);
    Check("and right comes back to DELETE", DescribeFocus(focus), "delete");
    MoveFocus(focus, Direction::RIGHT, friends, true, true);
    Check("right goes to the first row's first action", DescribeFocus(focus), "row 0 action 0");
    MoveFocus(focus, Direction::RIGHT, friends, true, true);
    Check("right goes along a row's actions", DescribeFocus(focus), "row 0 action 1");
    MoveFocus(focus, Direction::RIGHT, friends, true, true);
    Check("and stays on the last", DescribeFocus(focus), "row 0 action 1");
    MoveFocus(focus, Direction::DOWN, friends, true, true);
    Check("down to a row with one action lands on it", DescribeFocus(focus), "row 1 action 0");
    MoveFocus(focus, Direction::LEFT, friends, true, true);
    Check("left from a row's first action goes to DELETE", DescribeFocus(focus), "delete");
    MoveFocus(focus, Direction::RIGHT, friends, true, true);
    Check("and right comes back to the row it left", DescribeFocus(focus), "row 1 action 0");
    MoveFocus(focus, Direction::DOWN, friends, true, true);
    MoveFocus(focus, Direction::DOWN, friends, true, true);
    Check("down from the last row goes to the button", DescribeFocus(focus), "button");
    MoveFocus(focus, Direction::DOWN, friends, true, true);
    MoveFocus(focus, Direction::RIGHT, friends, true, true);
    Check("where down and right stay", DescribeFocus(focus), "button");
    MoveFocus(focus, Direction::UP, friends, true, true);
    Check("up goes back to the last row", DescribeFocus(focus), "row 2 action 0");
    MoveFocus(focus, Direction::UP, friends, true, true);
    MoveFocus(focus, Direction::UP, friends, true, true);
    MoveFocus(focus, Direction::UP, friends, true, true);
    Check("up on the first row stays", DescribeFocus(focus), "row 0 action 0");
    Focus onButton{Area::BUTTON, 0, 0};
    MoveFocus(onButton, Direction::LEFT, friends, true, true);
    Check("left from the button goes to DELETE", DescribeFocus(onButton), "delete");
    Focus empty;
    MoveFocus(empty, Direction::RIGHT, {}, true, true);
    Check("an empty list: right goes to the button", DescribeFocus(empty), "button");
    MoveFocus(empty, Direction::UP, {}, true, true);
    Check("and up stays on it", DescribeFocus(empty), "button");
    Focus alone;
    MoveFocus(alone, Direction::RIGHT, {}, false, true);
    Check("a pane with nothing to press keeps the highlight on DELETE", DescribeFocus(alone), "delete");
    Check("a pane that lost its button and its rows gives the highlight back",
          DescribeFocus(ClampFocus(Focus{Area::BUTTON, 0, 0}, {}, false, false)), "delete");
    Check("a row that is gone leaves the highlight on the button", DescribeFocus(ClampFocus(Focus{Area::ROW, 2, 0}, {}, true, false)), "button");
    // The list read again: the request received was accepted and sorts after the friend who is online.
    const std::array<Entry, 3> changed{MakeFriend(11, true, false, false), MakeFriend(10, false, false, false), MakeFriend(12, false, true, false)};
    Check("the highlight follows its user to another row, onto an action the row has",
          DescribeFocus(KeepFocus(Focus{Area::ROW, 0, 1}, 12, changed, true, true)), "row 2 action 0");
    Check("a user who left the list leaves the highlight on the row's place", DescribeFocus(KeepFocus(Focus{Area::ROW, 2, 0}, 99, changed, true, true)),
          "row 2 action 0");
    Check("a list that became shorter keeps the highlight inside it",
          DescribeFocus(KeepFocus(Focus{Area::ROW, 2, 0}, 99, std::span<const Entry>(changed.data(), 1), true, true)), "row 0 action 0");
    Focus inbox{Area::ROW, 0, 1};
    MoveFocus(inbox, Direction::DOWN, PaneRows::OfConversations(2), true, true);
    Check("the INBOX tab's rows are one thing to press each", DescribeFocus(inbox), "row 1 action 0");
    MoveFocus(inbox, Direction::RIGHT, PaneRows::OfConversations(2), true, true);
    MoveFocus(inbox, Direction::DOWN, PaneRows::OfConversations(2), true, true);
    Check("with the pane's button under them", DescribeFocus(inbox), "button");
    Check("a dialog that lost its friends gives the highlight to LOG IN", DescribeFocus(ClampFocus(Focus{Area::ROW, 2, 0}, {}, false, true)), "login");
}

// STAY LOGGED IN, over LOG IN and DELETE: when it can be pressed and how the highlight gets there.
void CheckStayFocus()
{
    using namespace dash::live_friends;
    using dash::live_profiles::Direction;
    Check("STAY LOGGED IN can be ticked while LOG IN can be pressed", CanStay(false, true, false) && !CanStay(false, false, false));
    Check("not for a profile with a pass code", !CanStay(false, true, true));
    Check("a ticked one can always be unticked", CanStay(true, false, false) && CanStay(true, false, true));
    const std::array<Entry, 1> friends{MakeFriend(11, true, false, false)};
    Focus focus{Area::LOGIN, 0, 0};
    MoveFocus(focus, Direction::UP, friends, true, true, false);
    Check("up from LOG IN stays while the box cannot be pressed", DescribeFocus(focus), "login");
    MoveFocus(focus, Direction::UP, friends, true, true, true);
    Check("else it goes to the box", DescribeFocus(focus), "stay");
    MoveFocus(focus, Direction::LEFT, friends, true, true, true);
    MoveFocus(focus, Direction::UP, friends, true, true, true);
    Check("where left and up stay", DescribeFocus(focus), "stay");
    MoveFocus(focus, Direction::DOWN, friends, true, true, true);
    Check("down goes to LOG IN", DescribeFocus(focus), "login");
    focus.area = Area::PROFILE;
    MoveFocus(focus, Direction::UP, friends, true, true, true);
    Check("up from DELETE goes to the box", DescribeFocus(focus), "stay");
    Check("a list read again leaves the highlight on it", DescribeFocus(KeepFocus(focus, 0, friends, true, true, true)), "stay");
    MoveFocus(focus, Direction::RIGHT, friends, true, true, true);
    Check("right goes to the friends", DescribeFocus(focus), "row 0 action 0");
    focus.area = Area::STAY;
    MoveFocus(focus, Direction::DOWN, {}, false, false, true);
    Check("down goes to DELETE while LOG IN cannot be pressed", DescribeFocus(focus), "delete");
    Check("a box that can no longer be pressed gives the highlight to LOG IN",
          DescribeFocus(ClampFocus(Focus{Area::STAY, 0, 0}, {}, false, true, false)), "login");
}

// The gamertag that is logged in as the dash starts.
void CheckLoginAtStart()
{
    using namespace dash::live_profiles;
    Profile pilot;
    pilot.id = 1;
    pilot.gamertag = "TestPilot";
    pilot.domain = "example.net";
    Profile wingmate = pilot;
    wingmate.id = 2;
    wingmate.gamertag = "WingMate";
    wingmate.requiresPasscode = true;
    Profile other = pilot;
    other.id = 3;
    other.domain = "example.org";
    const std::vector<Profile> profiles{pilot, wingmate, other};
    std::vector<dash::live_services::Service> services(2);
    services[0].label = "First";
    services[0].primaryDns = "192.0.2.10";
    services[0].domain = "example.net";
    services[1].label = "Second";
    services[1].primaryDns = "192.0.2.11";
    services[1].domain = "example.org";
    const std::vector<std::string> both{"testpilot@EXAMPLE.net", "TestPilot@example.org"};
    Check("the settings name a gamertag with its domain", FormatAddress(pilot), "TestPilot@example.net");
    Check("the active service's gamertag is logged in, letters in any case", FindLoginAtStart(profiles, services, 0, both) == 0);
    Check("another service active, that one's", FindLoginAtStart(profiles, services, 1, both) == 2);
    Check("none while no service is active", FindLoginAtStart(profiles, services, -1, both) == -1);
    Check("none for a service without one", FindLoginAtStart(profiles, services, 1, {"TestPilot@example.net"}) == -1);
    Check("none with a pass code", FindLoginAtStart(profiles, services, 0, {"WingMate@example.net"}) == -1);
    Check("none that is not on the console", FindLoginAtStart(profiles, services, 0, {"Bandit@example.net"}) == -1);
    auto Join = [](const std::vector<std::string> &addresses) {
        std::string text;
        for (const std::string &address : addresses)
            text += address + "|";
        return text;
    };
    Check("a tick moves within the service alone", Join(ChangeStay(both, wingmate, true)), "TestPilot@example.org|WingMate@example.net|");
    Check("unticking takes the service's one", Join(ChangeStay(both, pilot, false)), "TestPilot@example.org|");
    Check("the first tick", Join(ChangeStay({}, pilot, true)), "TestPilot@example.net|");
    Check("a ticked box", StaysLoggedIn(both, pilot) && StaysLoggedIn(both, other) && !StaysLoggedIn(both, wingmate));
    Check("a deleted gamertag's is dropped", Join(DropDeletedStays(both, {other})), "TestPilot@example.org|");
    Check("the toasts", FormatLoggedIn("TestPilot") + "|" + FormatLoggedOut("TestPilot") + "|" + FormatLoginFailed("TestPilot"),
          "TESTPILOT LOGGED IN|TESTPILOT LOGGED OUT|TESTPILOT LOGIN FAILED");
    auto ReadSetting = [&Join](const std::string &text) {
        return Join(dash::settings::Parse(xodk::runtime::files::ini::Document::ParseText(text)).stayLoggedIn);
    };
    Check("stay_logged_in is read", ReadSetting("stay_logged_in = TestPilot@example.net\n"), "TestPilot@example.net|");
    Check("one a service, a gamertag with a space, empty places left out", ReadSetting("stay_logged_in = Test Pilot@example.net , ,WingMate@example.org,\n"),
          "Test Pilot@example.net|WingMate@example.org|");
    Check("a file without it logs none in", ReadSetting("title_folder1 = E:\\A\n"), "");
}

std::string DescribeFriendsFailure(dash::live_friends::Change change, xodk::live::Result result, uint32_t serviceCode = 0)
{
    return dash::live_friends::DescribeFailure(change, result, serviceCode, "words of the SDK");
}

// What a sign-in or a change that failed reads as: the friends list's own cases, the words ADD and RECOVER use for
// what a sign-in shares with them, and Live's own for the rest.
void CheckFriendsFailures()
{
    using namespace dash::live_friends;
    using xodk::live::Result;
    Check("a gamertag the service does not know", DescribeFriendsFailure(Change::REQUEST, Result::NOT_IN_LIST), "UNKNOWN GAMERTAG");
    Check("an entry that left the list before its change", DescribeFriendsFailure(Change::ACCEPT, Result::NOT_IN_LIST), "NO LONGER IN FRIENDS LIST");
    Check("a full list", DescribeFriendsFailure(Change::REQUEST, Result::TABLE_FULL), "FRIENDS LIST FULL");
    Check("a friend or a request the list has", DescribeFriendsFailure(Change::REQUEST, Result::ALREADY_IN_LIST), "ALREADY IN FRIENDS LIST");
    Check("the profile's own gamertag", DescribeFriendsFailure(Change::REQUEST, Result::INVALID_ARGUMENT), "OWN GAMERTAG");
    Check("an answer to a request the profile sent itself, in the dash's words",
          DescribeFriendsFailure(Change::ACCEPT, Result::INVALID_ARGUMENT) + " | " + DescribeFriendsFailure(Change::DECLINE, Result::INVALID_ARGUMENT),
          "REQUEST WAS SENT BY THIS PROFILE | REQUEST WAS SENT BY THIS PROFILE");
    Check("a removal or a cancel Live refuses as an argument",
          DescribeFriendsFailure(Change::REMOVE, Result::INVALID_ARGUMENT) + " | " + DescribeFriendsFailure(Change::CANCEL, Result::INVALID_ARGUMENT),
          "NOT POSSIBLE FOR THIS ENTRY | NOT POSSIBLE FOR THIS ENTRY");
    std::string raw;
    for (Change change : {Change::REMOVE, Change::ACCEPT, Change::DECLINE, Change::CANCEL, Change::REQUEST})
        raw += DescribeFriendsFailure(change, Result::INVALID_ARGUMENT);
    Check("no friends action shows Live's raw words for it", raw.find("INVALID ARGUMENT") == std::string::npos);
    Check("a change while another runs", DescribeFriendsFailure(Change::REMOVE, Result::BUSY), "BUSY, TRY AGAIN");
    Check("the service not reached", DescribeFriendsFailure(Change::REQUEST, Result::SERVICE_UNREACHABLE), "SERVICE NOT REACHABLE");
    Check("a connection that was lost", DescribeFriendsFailure(Change::NONE, Result::CONNECTION_LOST), "SERVICE NOT REACHABLE");
    Check("no verdict in time", DescribeFriendsFailure(Change::REQUEST, Result::TIMED_OUT), "TIMED OUT");
    Check("the console's clock", DescribeFriendsFailure(Change::NONE, Result::CLOCK_SKEW), "CONSOLE CLOCK WRONG");
    Check("a console the service does not know", DescribeFriendsFailure(Change::NONE, Result::CONSOLE_NOT_REGISTERED),
          "CONSOLE REGISTRATION FAILED");
    Check("no network", DescribeFriendsFailure(Change::NONE, Result::NO_NETWORK), "NO NETWORK");
    Check("a wrong pass code", DescribeFriendsFailure(Change::NONE, Result::WRONG_PASSCODE), "WRONG PASS CODE");
    Check("a profile the service refuses", DescribeFriendsFailure(Change::NONE, Result::USER_REFUSED), "PROFILE REFUSED BY THE SERVICE");
    Check("a profile signed in on another console", DescribeFriendsFailure(Change::NONE, Result::SIGNED_IN_ELSEWHERE), "LOGGED IN ON ANOTHER CONSOLE");
    Check("a profile that is not stored", DescribeFriendsFailure(Change::NONE, Result::NO_ACCOUNT), "PROFILE NOT ON THIS CONSOLE");
    Check("the service's own refusal, with its code", DescribeFriendsFailure(Change::REMOVE, Result::SERVICE_FAILED, 0x80151234),
          "SERVICE REFUSED (0x80151234)");
    Check("any other result in Live's words", DescribeFriendsFailure(Change::NONE, Result::UPDATE_REQUIRED), "FAILED: WORDS OF THE SDK");
    bool told = true;
    for (int value = 0; value <= static_cast<int>(Result::CLOCK_SKEW); value++) {
        for (Change change : {Change::NONE, Change::REMOVE, Change::ACCEPT, Change::DECLINE, Change::CANCEL, Change::REQUEST})
            told = told && !DescribeFriendsFailure(change, static_cast<Result>(value)).empty();
    }
    Check("every result of Live's has words", told);
    Check("the notices' titles",
          std::string(GetFailureTitle(Change::REMOVE)) + " | " + GetFailureTitle(Change::ACCEPT) + " | " + GetFailureTitle(Change::DECLINE) + " | " +
              GetFailureTitle(Change::CANCEL) + " | " + GetFailureTitle(Change::REQUEST),
          "NOT REMOVED | NOT ACCEPTED | NOT DECLINED | NOT CANCELLED | REQUEST NOT SENT");
    Check("the pane's failure titles", std::string(LOGIN_FAILED) + " | " + LOGGED_OUT + " | " + FRIENDS_NOT_LOADED,
          "LOGIN FAILED | LOGGED OUT | FRIENDS NOT LOADED");
    // A failed sign-in shows one reason. Its figures are one line for the debug output, which is never drawn.
    using dash::live_friends::DescribeUnreadReplies;
    using dash::live_friends::FormatSignInDetails;
    using dash::live_friends::SignInFacts;
    Check("the figures of a failed sign-in, for the debug output",
          FormatSignInDetails(SignInFacts{.detailCode = 0x80151909, .ticketRequests = 7, .unreadReplies = 6, .unreadReplyType = 0x7E}),
          "detail code 0x80151909, ticket server error 0, 7 ticket and 0 gateway datagrams sent, 0 errors not acted on (last 0), "
          "6 replies not understood (first byte 0x7E)");
    Check("a ticket server that answered in a form that does not read is not \"not reachable\"",
          DescribeUnreadReplies(xodk::live::Result::SERVICE_UNREACHABLE, 6), "SERVICE REPLY NOT UNDERSTOOD");
    Check("a service that sent nothing is",
          DescribeUnreadReplies(xodk::live::Result::SERVICE_UNREACHABLE, 0) + DescribeFriendsFailure(Change::NONE, xodk::live::Result::SERVICE_UNREACHABLE),
          "SERVICE NOT REACHABLE");
    Check("any other result keeps its own reason, whatever was counted",
          DescribeUnreadReplies(xodk::live::Result::SERVICE_FAILED, 6) + DescribeUnreadReplies(xodk::live::Result::CONSOLE_NOT_REGISTERED, 6) +
              DescribeUnreadReplies(xodk::live::Result::CLOCK_SKEW, 6),
          "");
    Check("a refusal reads with the service's code alone",
          dash::live_friends::DescribeFailure(Change::NONE, xodk::live::Result::SERVICE_FAILED, 0x80150007, "words of the SDK"),
          "SERVICE REFUSED (0x80150007)");
    using dash::live_friends::DescribeOtherService;
    Check("a console set up for another service says whose",
          DescribeOtherService(xodk::live::Result::CONSOLE_NOT_REGISTERED, "insignia.live", "xb.live"), "CONSOLE SET UP FOR INSIGNIA.LIVE");
    Check("also without credentials to ask for a machine account with",
          DescribeOtherService(xodk::live::Result::NO_CONSOLE_CREDENTIALS, "insignia.live", "xb.live"), "CONSOLE SET UP FOR INSIGNIA.LIVE");
    Check("the same domain, an unknown one and another result keep the general reason",
          DescribeOtherService(xodk::live::Result::CONSOLE_NOT_REGISTERED, "XB.live", "xb.LIVE") +
              DescribeOtherService(xodk::live::Result::CONSOLE_NOT_REGISTERED, "", "xb.live") +
              DescribeOtherService(xodk::live::Result::CONSOLE_NOT_REGISTERED, "insignia.live", "") +
              DescribeOtherService(xodk::live::Result::SERVICE_UNREACHABLE, "insignia.live", "xb.live"),
          "");
}

// The services panel's CONSOLE ACCOUNT section: its line for an account, for none and for a disk that cannot be read,
// and its place under the list, which gives way by scrolling when the panel is short.
void CheckConsoleAccount()
{
    using dash::live_profiles::FormatConsoleAccount;
    using dash::live_profiles::GetConsoleAccountHeight;
    using dash::live_profiles::GetServiceListHeight;
    using xodk::live::Result;
    dash::live_profiles::ConsoleAccountLine stored = FormatConsoleAccount(Result::SUCCESS, "SN.987654321098", "xb.live");
    Check("a stored account reads as its service sees it, in capitals", stored.text == "SN.987654321098@XB.LIVE" && stored.isAccount);
    Check("one without a domain is its name", FormatConsoleAccount(Result::SUCCESS, "SN.987654321098", "").text, "SN.987654321098");
    dash::live_profiles::ConsoleAccountLine none = FormatConsoleAccount(Result::NO_ACCOUNT, "", "");
    Check("no stored account", none.text == "NONE" && !none.isAccount);
    Check("a disk that cannot be read", FormatConsoleAccount(Result::FAILED, "", "").text, "NOT READABLE");
    Check("any other result reads the same", FormatConsoleAccount(Result::OUT_OF_MEMORY, "x", "y").text, "NOT READABLE");
    Check("the section's words", std::string(dash::live_profiles::CONSOLE_ACCOUNT_HEADING) + "|" + dash::live_profiles::NO_CONSOLE_ACCOUNT + "|" +
                                     dash::live_profiles::CONSOLE_ACCOUNT_NOT_READABLE,
          "CONSOLE ACCOUNT|NONE|NOT READABLE");
    // The heading's row is 22 units and the text's 14 in the dash's fonts; a row of the list is 24.
    float account = GetConsoleAccountHeight(22, 14);
    Check("the section takes a gap, its heading, a gap, its line and the room under it", account == 6 + 22 + 4 + 14 + 2);
    // The account against the active service, and what enabling a service does to it.
    using dash::live_profiles::ConfigStatus;
    using dash::live_profiles::GetConfigLine;
    using dash::live_profiles::JudgeConfig;
    using dash::live_profiles::DescribeAccountSwitch;
    using dash::live_profiles::GetAccountDomain;
    Check("the stored account's domain is kept for the comparison", stored.domain == "xb.live" && none.domain.empty());
    Check("the active service's own account, whatever the case of its letters", JudgeConfig(true, "XB.live", "xb.LIVE") == ConfigStatus::OK);
    Check("an account of another service than the active one", JudgeConfig(true, "insignia.live", "xb.live") == ConfigStatus::MISMATCH);
    Check("nothing to say without a stored account, as with NONE and NOT READABLE",
          JudgeConfig(true, none.domain, "xb.live") == ConfigStatus::UNKNOWN && JudgeConfig(true, "", "") == ConfigStatus::UNKNOWN);
    Check("nor without an active service", JudgeConfig(false, "insignia.live", "") == ConfigStatus::UNKNOWN);
    dash::live_services::Service automatic;
    dash::live_services::Service listed{"XB LIVE", "192.0.2.10", "0.0.0.0", "xb.live"};
    dash::live_services::Service unnamed{"Other", "192.0.2.11", "0.0.0.0", ""};
    Check("a listed service's accounts carry its domain; Default and a service without a domain give none, so no account is set for them",
          GetAccountDomain(automatic) + "|" + GetAccountDomain(listed) + "|" + GetAccountDomain(unnamed), "|xb.live|");
    Check("Default with a stored account cannot be validated", JudgeConfig(true, "xbox.com", GetAccountDomain(automatic)) == ConfigStatus::NOT_VALIDATED &&
                                                                   JudgeConfig(true, "xb.live", GetAccountDomain(automatic)) == ConfigStatus::NOT_VALIDATED);
    Check("nor a service listed without a domain", JudgeConfig(true, "insignia.live", GetAccountDomain(unnamed)) == ConfigStatus::NOT_VALIDATED);
    Check("Default without a stored account shows no line", JudgeConfig(true, "", GetAccountDomain(automatic)) == ConfigStatus::UNKNOWN);
    Check("the line's words", std::string(GetConfigLine(ConfigStatus::OK)) + "|" + GetConfigLine(ConfigStatus::MISMATCH) + "|" +
                                  GetConfigLine(ConfigStatus::NOT_VALIDATED),
          "XBOX LIVE SERVICE CONFIG OK|CONSOLE ACCOUNT DOES NOT MATCH SERVICE|CONSOLE ACCOUNT NOT VALIDATED");
    Check("nothing to say shows no line", GetConfigLine(ConfigStatus::UNKNOWN) == nullptr);
    Check("the longest line fits the tab at 640 units of screen and 7 units a character",
          static_cast<float>(std::string(dash::live_profiles::CONFIG_MISMATCH).size()) * 7 <= 640 - 16 - 28);
    // The request for the console's account: when it is made, what ends it, and what the log says of its end.
    using dash::live_profiles::Activity;
    using dash::live_profiles::CancelsAccountSetup;
    using dash::live_profiles::DescribeAccountSetup;
    using dash::live_profiles::NeedsAccountSetup;
    Check("a stored account of another service than the active one is set up", NeedsAccountSetup(true, "team-assembly.com", "xb.live"));
    Check("and so is a console without an account", NeedsAccountSetup(true, "", "xb.live"));
    Check("an account that is the service's already is not", !NeedsAccountSetup(true, "XB.live", "xb.LIVE"));
    Check("nor is anything for Default or a service without a domain", !NeedsAccountSetup(true, "team-assembly.com", GetAccountDomain(automatic)) &&
                                                                         !NeedsAccountSetup(true, "team-assembly.com", GetAccountDomain(unnamed)));
    Check("nor with a store that could not be read", !NeedsAccountSetup(false, "", "xb.live"));
    using dash::live_profiles::FormatConsoleAccount;
    using dash::live_profiles::IsStoreRead;
    Check("a store is read when it gives an account or none",
          IsStoreRead(FormatConsoleAccount(xodk::live::Result::SUCCESS, "SN.1", "xb.live")) &&
              IsStoreRead(FormatConsoleAccount(xodk::live::Result::NO_ACCOUNT, "", "")) &&
              !IsStoreRead(FormatConsoleAccount(xodk::live::Result::FAILED, "", "")));
    std::string cancelling;
    for (Activity activity : {Activity::CHANGE_TAB, Activity::START_TITLE, Activity::CHANGE_NETWORK, Activity::REMOTE_LAUNCH, Activity::EXIT_DASH,
                              Activity::NETWORK_DOWN})
        cancelling += CancelsAccountSetup(activity) ? '1' : '0';
    Check("the work goes on behind another tab; a title, the network's settings, a launch from the PC, the exit and a network that drops end it",
          cancelling, "011111");
    // The tab is veiled as without a network while the work runs; the network's reason wins; the foot line has results alone.
    using dash::live_profiles::Availability;
    using dash::live_profiles::GetTabAvailability;
    const Availability up{true, ""};
    const Availability down{false, "WAITING FOR DHCP"};
    auto DescribeTab = [](const Availability &availability) {
        return std::string(availability.enabled ? "in use" : "veiled: ") + availability.reason;
    };
    Check("no work: the tab is in use", DescribeTab(GetTabAvailability(up, "")) + " | " + DescribeTab(GetTabAvailability(up, nullptr)), "in use | in use");
    Check("the console's account being set up veils it, and it takes no press",
          DescribeTab(GetTabAvailability(up, dash::live_profiles::SETTING_UP_TEXT)), "veiled: SETTING UP CONSOLE ACCOUNT...");
    Check("so does the console being registered", DescribeTab(GetTabAvailability(up, "REGISTERING CONSOLE WITH XB LIVE...")),
          "veiled: REGISTERING CONSOLE WITH XB LIVE...");
    Check("a network that is not up says so, whatever the work", DescribeTab(GetTabAvailability(down, dash::live_profiles::SETTING_UP_TEXT)),
          "veiled: WAITING FOR DHCP");
    std::string footLines;
    for (dash::live_profiles::ConfigStatus status : {dash::live_profiles::ConfigStatus::OK, dash::live_profiles::ConfigStatus::MISMATCH,
                                                      dash::live_profiles::ConfigStatus::NOT_VALIDATED})
        footLines += std::string(dash::live_profiles::GetConfigLine(status)) + "|";
    Check("the foot line's texts are results: none tells of work under way",
          footLines == "XBOX LIVE SERVICE CONFIG OK|CONSOLE ACCOUNT DOES NOT MATCH SERVICE|CONSOLE ACCOUNT NOT VALIDATED|" &&
              footLines.find("...") == std::string::npos && dash::live_profiles::GetConfigLine(dash::live_profiles::ConfigStatus::UNKNOWN) == nullptr);
    Check("the whole work ends within two minutes of its first request", dash::live_profiles::ACCOUNT_SETUP_LIMIT_MS == 120000);
    Check("a work that ran into its limit says so in the log", DescribeAccountSetup(Result::TIMED_OUT, "XB LIVE", ""),
          "console account setup for XB LIVE not finished in time");
    Check("the log: an account set, none given, a service not reached, a cancelled request, anything else",
          DescribeAccountSetup(Result::SUCCESS, "XB LIVE", "") + " | " + DescribeAccountSetup(Result::CONSOLE_NOT_REGISTERED, "XB LIVE", "") + " | " +
              DescribeAccountSetup(Result::NO_CONSOLE_CREDENTIALS, "XB LIVE", "") + " | " +
              DescribeAccountSetup(Result::SERVICE_UNREACHABLE, "XB LIVE", "") + " | " + DescribeAccountSetup(Result::CANCELLED, "XB LIVE", "") + " | " +
              DescribeAccountSetup(Result::CLOCK_SKEW, "XB LIVE", "words of the SDK"),
          "console account set for XB LIVE | XB LIVE gave this console no account | XB LIVE gave this console no account | XB LIVE not reachable | "
          "console account setup for XB LIVE cancelled | console account not set for XB LIVE: words of the SDK");
    Check("the network is waited for 30 seconds", dash::live_profiles::ACCOUNT_SETUP_WAIT_MS == 30000);
    using dash::live_profiles::DescribeNotRegistered;
    Check("a service that refused the console is named at the tab's foot and in a failure's reason",
          DescribeNotRegistered(Result::CONSOLE_NOT_REGISTERED, "Xb Live"), "CONSOLE NOT REGISTERED WITH XB LIVE");
    Check("only that result reads so, and only with a name",
          DescribeNotRegistered(Result::SERVICE_UNREACHABLE, "Xb Live") + DescribeNotRegistered(Result::NO_CONSOLE_CREDENTIALS, "Xb Live") +
              DescribeNotRegistered(Result::CANCELLED, "Xb Live") + DescribeNotRegistered(Result::SUCCESS, "Xb Live") +
              DescribeNotRegistered(Result::CONSOLE_NOT_REGISTERED, ""),
          "");
    Check("the line fits the tab at 640 units of screen with the longest shipped name, at 7 units a character",
          static_cast<float>(DescribeNotRegistered(Result::CONSOLE_NOT_REGISTERED, "XODK Live").size()) * 7 <= 640 - 16 - 28);
    Check("a refusal is no silence in the log",
          DescribeAccountSetup(Result::CONSOLE_NOT_REGISTERED, "Insignia", "") == "Insignia gave this console no account" &&
              DescribeAccountSetup(Result::SERVICE_UNREACHABLE, "Insignia", "") == "Insignia not reachable");
    Check("enabling a service whose account is kept", DescribeAccountSwitch(Result::SUCCESS, "xb.live", "success"), "console account set for xb.live");
    Check("one whose account is not kept", DescribeAccountSwitch(Result::NO_ACCOUNT, "xb.live", "no account"), "no console account kept for xb.live");
    Check("and a disk that fails", DescribeAccountSwitch(Result::FAILED, "xb.live", "failed"), "console account not set for xb.live: failed");
    // Default, the shipped file's three services and one more.
    Check("a list that fits is as tall as its rows, and the section follows it", GetServiceListHeight(5, 24, 260, 0, account) == 5 * 24);
    Check("with the custom servers' line under it too", GetServiceListHeight(5, 24, 260, 20, account) == 5 * 24);
    Check("a panel too short for the rows shortens the list, never the section", GetServiceListHeight(5, 24, 150, 0, account) == 150 - account);
    Check("seventeen services scroll in what is left", GetServiceListHeight(17, 24, 260, 20, account) == 260 - 20 - account);
    Check("the list keeps one row at least", GetServiceListHeight(5, 24, 30, 20, account) == 24);
    // The account at 7 units a character against the panel's inner width at 640 and at 854 units of screen.
    for (float screenWidth : {640.0f, 854.0f}) {
        dash::live_profiles::Split split = dash::live_profiles::SplitPanel(8, screenWidth - 16, 6, 6);
        float needed = static_cast<float>(stored.text.size()) * 7;
        Check("the account's 23 characters at a screen " + std::to_string(static_cast<int>(screenWidth)) + " units wide: " +
                  (needed <= split.leftWidth - 16 ? "fit" : "are shortened with an ellipsis"),
              split.leftWidth > 16);
    }
}

// A console registered over a service's web interface: when, the request's and the reply's forms for each service's row,
// the steps after a reply, and the texts, none of which holds a value of the console.
void CheckConsoleRegistration()
{
    using namespace dash::console_registration;
    using xodk::live::Result;
    const Endpoint *xbLive = FindEndpoint("XB.Live");
    const Endpoint *insignia = FindEndpoint("insignia.live");
    Check("two services have a row, found by their domains whatever the case", xbLive != nullptr && insignia != nullptr && xbLive != insignia);
    Check("no other service has one", FindEndpoint("team-assembly.com") == nullptr && FindEndpoint("xbox.com") == nullptr && FindEndpoint("") == nullptr);
    if (xbLive == nullptr || insignia == nullptr)
        return;
    Check("where each is asked", std::string(xbLive->host) + xbLive->path + ":" + std::to_string(xbLive->port) + " | " + insignia->host +
                                     insignia->path + ":" + std::to_string(insignia->port),
          "online.xb.live/api/v1/xbox:443 | insignia.live/api/v1/xbox:443");
    // When: the set-up ended with the service refusing or not knowing the console, once.
    Check("a refused console at a service with a row is registered", NeedsRegistration("xb.live", Result::CONSOLE_NOT_REGISTERED, false) &&
                                                                        NeedsRegistration("insignia.live", Result::CONSOLE_NOT_REGISTERED, false));
    Check("once", !NeedsRegistration("xb.live", Result::CONSOLE_NOT_REGISTERED, true));
    Check("never at a service without a row", !NeedsRegistration("team-assembly.com", Result::CONSOLE_NOT_REGISTERED, false));
    std::string others;
    for (Result result : {Result::SUCCESS, Result::SERVICE_UNREACHABLE, Result::CANCELLED, Result::NO_CONSOLE_CREDENTIALS, Result::TIMED_OUT,
                          Result::CLOCK_SKEW})
        others += NeedsRegistration("xb.live", result, false) ? '1' : '0';
    Check("never after a set-up that succeeded, was silent, was cancelled or failed otherwise", others, "000000");

    // The request, from known values.
    ConsoleValues console;
    std::memcpy(console.serialNumber.data(), "987654321098", 12);
    console.networkAddress = {0x00, 0x50, 0xF2, 0xAB, 0xCD, 0xEF};
    for (size_t index = 0; index < 16; index++) {
        console.storedOnlineKey[index] = static_cast<uint8_t>(0xA0 + index);
        console.hardDiskKey[index] = static_cast<uint8_t>(0x10 + index);
    }
    std::vector<dash::live_profiles::Profile> profiles(4);
    profiles[0].gamertag = "TestPilot";
    profiles[0].domain = "xb.live";
    profiles[0].verified = true;
    profiles[1].gamertag = "TestPilot";
    profiles[1].domain = "insignia.live";
    profiles[1].verified = true;
    profiles[2].gamertag = "Say \"hi\"";
    profiles[2].domain = "XB.LIVE";
    profiles[2].verified = true;
    profiles[3].gamertag = "Broken";
    profiles[3].domain = "xb.live";
    std::vector<std::string> gamertags = ListGamertags(profiles, "xb.live");
    Check("the service is told of its own profiles alone, whose records read",
          gamertags.size() == 2 && gamertags[0] == "TestPilot" && gamertags[1] == "Say \"hi\"");
    Check("xb.live's body: the four values in lower-case hexadecimal, and its gamertags", BuildBody(*xbLive, console, gamertags),
          "{\"serial_number\":\"987654321098\",\"mac_address\":\"00:50:f2:ab:cd:ef\",\"online_key\":\"a0a1a2a3a4a5a6a7a8a9aaabacadaeaf\","
          "\"hdd_key\":\"101112131415161718191a1b1c1d1e1f\",\"gamertags\":[\"TestPilot\",\"Say \\\"hi\\\"\"]}");
    Check("a console without a profile of the service sends an empty list",
          BuildBody(*xbLive, console, {}).ends_with("\"gamertags\":[]}"));
    Check("Insignia's body: three members, the keys in capitals, no network address and no gamertag", BuildBody(*insignia, console, gamertags),
          "{\"serial_number\":\"987654321098\",\"hdd_key\":\"101112131415161718191A1B1C1D1E1F\","
          "\"online_key\":\"A0A1A2A3A4A5A6A7A8A9AAABACADAEAF\"}");
    Check("the request's head, with the dash's own name", BuildRequest(*xbLive, "0.1.15", "{}"),
          "POST /api/v1/xbox HTTP/1.1\r\nHost: online.xb.live\r\nUser-Agent: XODK-Dash/0.1.15\r\nAccept: application/json\r\n"
          "Content-Type: application/json\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
    Check("Insignia's goes to its own host", BuildRequest(*insignia, "0.1.15", "{}").find("\r\nHost: insignia.live\r\n") != std::string::npos);

    // What a service does not take is never sent.
    Check("xb.live has nothing against a console's values", CheckConsole(*xbLive, ConsoleValues{}) == Outcome::REGISTERED);
    Check("Insignia takes this console's", CheckConsole(*insignia, console) == Outcome::REGISTERED);
    ConsoleValues zeroKey = console;
    zeroKey.hardDiskKey = {};
    Check("Insignia takes no hard-disk key of zeros", CheckConsole(*insignia, zeroKey) == Outcome::HARD_DISK_KEY_NOT_TAKEN);
    ConsoleValues badSerial = console;
    badSerial.serialNumber[11] = 'X';
    Check("nor a serial number that is not 12 digits", CheckConsole(*insignia, badSerial) == Outcome::SERIAL_NUMBER_NOT_TAKEN);

    // The reply.
    auto Describe = [](const Endpoint &endpoint, const std::string &reply) {
        Reply parsed = ParseReply(endpoint, reply);
        char id[24];
        std::snprintf(id, sizeof(id), "%016llX", static_cast<unsigned long long>(parsed.machineId));
        const char *names[] = {"registered", "keys rejected", "too many requests", "hard disk key", "serial number", "not reachable",
                               "certificate", "other status", "not understood", "cancelled", "certificates not readable"};
        return std::string(names[static_cast<size_t>(parsed.outcome)]) + " " + std::to_string(parsed.status) + " " + id + " " +
               (parsed.machineKey[0] == 0x90 && parsed.machineKey[15] == 0x9F ? "key" : "no key") + " [" + parsed.rejection + "]";
    };
    const std::string ok = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n";
    const std::string key = "\"machine_account_key\":\"909192939495969798999a9b9c9d9e9f\"";
    Check("xb.live's 200 with the key, the id as a number and users", Describe(*xbLive, ok + "{" + key + ",\"machine_xuid\":18014398509482000,"
                                                                                  "\"users\":[{\"gamertag\":\"TestPilot\",\"xuid\":1}]}"),
          "registered 200 0040000000000010 key []");
    Check("without users, the id as hexadecimal text under its other name", Describe(*xbLive, ok + "{" + key + ",\"xuid\":\"0xFA00000000001234\"}"),
          "registered 200 FA00000000001234 key []");
    Check("the id as decimal text", Describe(*xbLive, ok + "{" + key + ",\"machine_xuid\":\"1234\"}"), "registered 200 00000000000004D2 key []");
    Check("a 200 without the key", Describe(*xbLive, ok + "{\"machine_xuid\":1234}"), "not understood 200 0000000000000000 no key []");
    Check("a 200 without an id", Describe(*xbLive, ok + "{" + key + "}"), "not understood 200 0000000000000000 no key []");
    Check("a 200 with a key that is no 32 digits", Describe(*xbLive, ok + "{\"machine_account_key\":\"9091\",\"machine_xuid\":1234}"),
          "not understood 200 0000000000000000 no key []");
    Check("a 200 whose body is no JSON", Describe(*xbLive, ok + "<html>"), "not understood 200 0000000000000000 no key []");
    Check("xb.live's 422", Describe(*xbLive, "HTTP/1.1 422 Unprocessable\r\n\r\n{\"message\":\"no\"}"), "keys rejected 422 0000000000000000 no key []");
    Check("another status", Describe(*xbLive, "HTTP/1.1 503 Busy\r\n\r\n"), "other status 503 0000000000000000 no key []");
    Check("xb.live has no status for too many requests", Describe(*xbLive, "HTTP/1.1 429 Slow\r\n\r\n"), "other status 429 0000000000000000 no key []");
    Check("text that is no reply", Describe(*xbLive, "garbage"), "not understood 0 0000000000000000 no key []");
    Check("Insignia's 200 is judged by its status alone: nothing of the reply is kept", Describe(*insignia, ok + "{\"anything\":true}"),
          "registered 200 0000000000000000 no key []");
    Check("its 422 with texts under errors gives the first, when it is short",
          Describe(*insignia, "HTTP/1.1 422 Unprocessable\r\n\r\n1f\r\n{\"errors\":{\"hdd_key\":[\"HDD key invalid\",\"second\"]}}\r\n0\r\n"),
          "keys rejected 422 0000000000000000 no key [HDD key invalid]");
    Check("a long text is not repeated",
          Describe(*insignia, "HTTP/1.1 422 X\r\n\r\n{\"errors\":[\"" + std::string(60, 'x') + "\"]}"), "keys rejected 422 0000000000000000 no key []");
    Check("a 422 without texts", Describe(*insignia, "HTTP/1.1 422 X\r\n\r\nnot json"), "keys rejected 422 0000000000000000 no key []");
    Check("its 429", Describe(*insignia, "HTTP/1.1 429 Too Many\r\n\r\n"), "too many requests 429 0000000000000000 no key []");

    // The steps after a reply.
    auto Walk = [](std::string_view domain, Step step, Result result, Outcome outcome) {
        Next next = GetNextStep(step, StepEnd{result, outcome}, domain);
        const char *names[] = {"setting up", "registering", "setting up again", "proving", "done"};
        return std::string(names[static_cast<size_t>(next.step)]) + (next.storesAccount ? " stores" : "") +
               (next.waitMilliseconds != 0 ? " waits " + std::to_string(next.waitMilliseconds) : "");
    };
    Check("a refused set-up goes on to the registration", Walk("xb.live", Step::SETTING_UP, Result::CONSOLE_NOT_REGISTERED, Outcome::REGISTERED),
          "registering");
    Check("a set-up that succeeded, or a service without a row, is done",
          Walk("xb.live", Step::SETTING_UP, Result::SUCCESS, Outcome::REGISTERED) + " | " +
              Walk("team-assembly.com", Step::SETTING_UP, Result::CONSOLE_NOT_REGISTERED, Outcome::REGISTERED),
          "done | done");
    Check("a registered console is set up again", Walk("xb.live", Step::REGISTERING, Result::SUCCESS, Outcome::REGISTERED), "setting up again");
    std::string ends;
    for (Outcome outcome : {Outcome::KEYS_REJECTED, Outcome::TOO_MANY_REQUESTS, Outcome::HARD_DISK_KEY_NOT_TAKEN, Outcome::SERIAL_NUMBER_NOT_TAKEN,
                            Outcome::NOT_REACHABLE, Outcome::CERTIFICATE_NOT_ACCEPTED, Outcome::CERTIFICATES_NOT_READABLE, Outcome::OTHER_STATUS,
                            Outcome::REPLY_NOT_UNDERSTOOD})
        ends += Walk("xb.live", Step::REGISTERING, Result::SUCCESS, outcome) + " ";
    Check("any other outcome of the registration is the end", ends, "done done done done done done done done done ");
    Check("the second set-up succeeded: done, and nothing of the reply is stored",
          Walk("xb.live", Step::SETTING_UP_AGAIN, Result::SUCCESS, Outcome::REGISTERED), "done");
    Check("xb.live's account from the reply is stored only when the second set-up is refused, and then proved",
          Walk("xb.live", Step::SETTING_UP_AGAIN, Result::CONSOLE_NOT_REGISTERED, Outcome::REGISTERED), "proving stores");
    Check("Insignia's reply gives none: the request is made once more after three seconds",
          Walk("insignia.live", Step::SETTING_UP_AGAIN, Result::CONSOLE_NOT_REGISTERED, Outcome::REGISTERED), "proving waits 3000");
    Check("the proof is the end, whatever it says", Walk("xb.live", Step::PROVING, Result::CONSOLE_NOT_REGISTERED, Outcome::REGISTERED) + " | " +
                                                      Walk("insignia.live", Step::PROVING, Result::SUCCESS, Outcome::REGISTERED),
          "done | done");

    // The texts: none holds a value of the console.
    Check("the veil while a service is asked", FormatBusyText("Xb Live") + " | " + FormatBusyText("Insignia"),
          "REGISTERING CONSOLE WITH XB LIVE... | REGISTERING CONSOLE WITH INSIGNIA...");
    std::string lines = DescribeStart("XB LIVE") + "\n";
    Reply reply;
    reply.machineId = 0xFA00000000001234;
    reply.machineKey.fill(0x9A);
    reply.status = 503;
    for (Outcome outcome : {Outcome::REGISTERED, Outcome::KEYS_REJECTED, Outcome::TOO_MANY_REQUESTS, Outcome::HARD_DISK_KEY_NOT_TAKEN,
                            Outcome::SERIAL_NUMBER_NOT_TAKEN, Outcome::NOT_REACHABLE, Outcome::CERTIFICATE_NOT_ACCEPTED,
                            Outcome::CERTIFICATES_NOT_READABLE, Outcome::OTHER_STATUS, Outcome::REPLY_NOT_UNDERSTOOD, Outcome::CANCELLED}) {
        reply.outcome = outcome;
        lines += DescribeOutcome(reply, "XB LIVE") + "\n";
    }
    reply.outcome = Outcome::KEYS_REJECTED;
    reply.rejection = "HDD key invalid";
    lines += DescribeOutcome(reply, "Insignia") + "\n" + DescribeNoAccountYet("Insignia") + "\n";
    Check("the activity log's lines", lines,
          "registering this console with XB LIVE\nXB LIVE registered this console\nXB LIVE rejected this console's keys\n"
          "XB LIVE: too many requests, try later\nXB LIVE does not take this console's hard disk key\n"
          "XB LIVE does not take this console's serial number\nXB LIVE's registration not reachable\nXB LIVE's certificate not accepted\n"
          "certificate list not readable, restart XODK Dash\n"
          "XB LIVE's registration answered 503\nXB LIVE's registration reply not understood\nregistration with XB LIVE cancelled\n"
          "Insignia: HDD key invalid\nInsignia accepted the registration and gave no account yet\n");
    Check("no line holds a key, an id or the serial number",
          lines.find("9a9a") == std::string::npos && lines.find("9A9A") == std::string::npos && lines.find("FA00") == std::string::npos &&
              lines.find("1234") == std::string::npos && lines.find("987654321098") == std::string::npos && lines.find("101112") == std::string::npos);
    Check("the mechanism is on", ENABLED);
}

// The widest text a row must hold at a width of 7 units a character, about the dash's text font with its letter
// spacing: a gamertag of 15 characters, and the longest status.
constexpr float TEST_CHARACTER_WIDTH = 7;

std::string DescribeLayoutFit(float screenWidth)
{
    using namespace dash::live_friends;
    // The dialog as the screen places it: in the room from the logo down to the legend, with a title 22 units high.
    Layout layout = PlaceDialog(screenWidth, 108, 442, 22);
    std::string problems;
    if (layout.frame.x < 0 || layout.frame.x + layout.frame.width > screenWidth)
        problems += " frame off the screen;";
    if (layout.frame.y < 108 || layout.frame.y + layout.frame.height > 442)
        problems += " frame over the logo or the legend;";
    if (layout.profile.x < layout.frame.x + PANE_PADDING || layout.friends.x + layout.friends.width > layout.frame.x + layout.frame.width - PANE_PADDING)
        problems += " panes outside the frame;";
    if (layout.friends.x - (layout.profile.x + layout.profile.width) != PANE_GAP)
        problems += " panes not a gap apart;";
    if (layout.profile.y < layout.frame.y + 22 || layout.profile.y + layout.profile.height > layout.frame.y + layout.frame.height - PANE_PADDING)
        problems += " panes over the title or the frame's foot;";
    if (layout.friends.width <= layout.profile.width)
        problems += " friends pane not the wider one;";
    // The left pane's widest fact: "ACCOUNT SLOT" before "2026-03-09 17:42 UTC", whose digits take 6 units each.
    if (layout.profile.width - 2 * PANE_PADDING < 12 * TEST_CHARACTER_WIDTH + 10 + 20 * 6)
        problems += " a login time does not fit the profile pane;";
    // Nine facts of 19 units under the heading, over the reason and the buttons.
    if (layout.profile.height < 30 + 9 * 19 + 18 + 24 + PANE_PADDING)
        problems += " the facts do not fit the profile pane;";
    if (layout.rowTextWidth < 16 * TEST_CHARACTER_WIDTH)
        problems += " REQUEST RECEIVED does not fit beside two actions;";
    if (ROW_ACTION_WIDTH - 4 < 7 * TEST_CHARACTER_WIDTH)
        problems += " DECLINE does not fit its button;";
    // The reason under the facts and the pane's lines: the longest fixed ones.
    if (layout.friends.width - 2 * PANE_PADDING < 39 * TEST_CHARACTER_WIDTH)
        problems += " PROFILE REFUSED BY THE SERVICE does not fit the friends pane;";
    return problems.empty() ? "fits" : problems;
}

// A row's status as the screen makes it for a friend in a title, with the name the dash chose for the title.
std::string DescribePlaying(uint32_t titleId, std::string_view scanned, std::string_view saved)
{
    constexpr uint32_t OWN_TITLE_ID = 0x584B0064;
    std::string status;
    dash::live_friends::FillPattern(dash::live_friends::PLAYING_PATTERN,
                                      dash::live_friends::ChooseTitleName(titleId, scanned, saved, OWN_TITLE_ID), status);
    return status;
}

// How the title a friend is in is named: from the title folders, else the saved data, else as the dash itself, else
// by its ID; and the names kept for the dialog's life.
void CheckFriendTitles()
{
    using namespace dash::live_friends;
    Check("a title in the title folders", DescribePlaying(0x4D530004, "Kart Racer", "Kart Racer (saved)"), "PLAYING Kart Racer");
    Check("a title that left saved data", DescribePlaying(0x4D530004, "", "Kart Racer"), "PLAYING Kart Racer");
    Check("a title this console cannot name: its ID", DescribePlaying(0x4D530004, "", ""), "PLAYING 4D530004");
    Check("an ID with leading zeros keeps eight digits", DescribePlaying(0x00000ABC, "", ""), "PLAYING 00000ABC");
    Check("the dash's own ID", DescribePlaying(0x584B0064, "", ""), "PLAYING XODK DASH");
    Check("the dash found in a title folder has its certificate's name", DescribePlaying(0x584B0064, "XODK Dash", ""), "PLAYING XODK Dash");
    std::string status = "a text that was here before";
    FillPattern("JOUE A %s MAINTENANT", "KART", status);
    Check("a translated pattern keeps its words around the name", status, "JOUE A KART MAINTENANT");
    FillPattern("SPIELT", "KART", status);
    Check("a pattern without a place has the name after it", status, "SPIELT KART");
    FillPattern(HEADING_PATTERN, "Test Pilot", status);
    Check("the dialog's heading: one word, a colon, a space, the gamertag as stored", status, "GAMERTAG: Test Pilot");
    Check("the left pane's button", std::string(DELETE_BUTTON), "DELETE GAMERTAG");
    Check("its reason line keeps the action's own word", std::string(dash::live_profiles::GetActionLabel(dash::live_profiles::Action::DELETE_PROFILE)),
          "DELETE");
    // The dash's title folders as scanned: two titles with IDs, one XBE that names none.
    TestDisk disk;
    disk.folders["E:\\Games"] = {Folder("Kart"), Folder("Plain")};
    disk.folders["E:\\Games\\Kart"] = {File("default.xbe")};
    disk.folders["E:\\Games\\Plain"] = {File("default.xbe")};
    disk.certificateNames["E:\\Games\\Kart\\default.xbe"] = "Kart Racer";
    disk.titleIds["E:\\Games\\Kart\\default.xbe"] = 0x4D530004;
    disk.titleIds["E:\\Games\\Plain\\default.xbe"] = 0x4D530005;
    dash::titles::TitleList list;
    dash::titles::ListFolder(disk.Open(), "E:\\Games", "E:\\Games", false, &list);
    Check("the scan keeps each XBE's title ID", list.titles.size() == 2 && list.titles[0].titleId == 0x4D530004 && list.titles[1].titleId == 0x4D530005);
    Check("a scanned title is found by its ID", std::string(dash::titles::FindTitleName(list, 0x4D530004)), "Kart Racer");
    Check("one whose certificate names none is not", dash::titles::FindTitleName(list, 0x4D530005).empty());
    Check("nor a title that is not there, nor ID 0", dash::titles::FindTitleName(list, 0x4D530099).empty() && dash::titles::FindTitleName(list, 0).empty());
    // The names kept for the dialog's life.
    static TitleNames names;
    Check("no name before a title was seen", FindTitleName(names, 0x4D530004) == -1 && GetTitleName(names, -1).empty());
    int kart = AddTitleName(names, 0x4D530004, "KART RACER");
    Check("a name is kept and found by its ID", kart == 0 && FindTitleName(names, 0x4D530004) == 0 && GetTitleName(names, kart) == "KART RACER");
    // 62 characters of two bytes, one of one and one of three, at bytes 125 to 127: the cut at 127 bytes falls inside
    // the last and goes back to its start.
    std::string wide;
    for (int index = 0; index < 62; index++)
        wide += "\xC3\x89";
    wide += "a\xE3\x82\xB2tail";
    int place = AddTitleName(names, 0x4D530006, wide);
    Check("a name too long for its buffer is cut between two characters", GetTitleName(names, place) == wide.substr(0, 125));
    bool kept = true;
    for (uint32_t id = 1; names.count < MOST_TITLE_NAMES; id++)
        kept = kept && AddTitleName(names, id, "N") >= 0;
    Check("the names fill up", kept && names.count == MOST_TITLE_NAMES);
    Check("and a full set refuses another", AddTitleName(names, 0x99990000, "LATE") == -1);
    names.count = 0;
    Check("emptied, it starts over", AddTitleName(names, 0x99990000, "LATE") == 0 && FindTitleName(names, 0x4D530004) == -1);
}

// A status of a friend in a title in a row with one action, at 7 units a character: what has room, and what the
// screen cuts with an ellipsis (ui::ShortenToWidth, tested in tests/ui_host).
void CheckPlayingFit()
{
    using namespace dash::live_friends;
    Layout narrow = PlaceDialog(640, 108, 442, 22);
    Layout wide = PlaceDialog(854, 108, 442, 22);
    float narrowRoom = GetRowTextWidth(narrow.friends, 1);
    float wideRoom = GetRowTextWidth(wide.friends, 1);
    Check("a row with one action has more room for text than one with two",
          narrowRoom == 250 && wideRoom == 250 && GetRowTextWidth(narrow.friends, 2) == narrow.rowTextWidth);
    // "PLAYING " and eight hex digits; "PLAYING " and a name of 40 characters, the longest a certificate holds.
    float unknown = (8 + 8) * TEST_CHARACTER_WIDTH;
    float longest = (8 + 40) * TEST_CHARACTER_WIDTH;
    Check("640 wide: a title's ID fits", unknown <= narrowRoom);
    Check("640 wide: a name of 27 characters fits, the longest is cut", (8 + 27) * TEST_CHARACTER_WIDTH <= narrowRoom && longest > narrowRoom);
    Check("a gamertag has its own line in either", 15 * TEST_CHARACTER_WIDTH <= narrow.rowTextWidth);
    // The heading in the large font, 18 units high against the text's 11: about 12 units a character. The longest
    // is "GAMERTAG: " and a gamertag of 15 characters; the screen gives it the frame's width less 24 units.
    constexpr float LARGE_CHARACTER_WIDTH = 12;
    float heading = (10 + 15) * LARGE_CHARACTER_WIDTH;
    Check("the heading with a gamertag of 15 characters fits at both widths", heading <= narrow.frame.width - 24 && heading <= wide.frame.width - 24);
    // The button spans the left pane.
    float button = 15 * TEST_CHARACTER_WIDTH;
    Check("DELETE GAMERTAG fits its button at both widths",
          button <= narrow.profile.width - 2 * PANE_PADDING - 4 && button <= wide.profile.width - 2 * PANE_PADDING - 4);
}

// The tab's texts name the gamertag in one word, and the longest field check has room under a form page's rows: XODK
// UI's form page is 480 units wide at both screen widths with 12 units of padding at each side (ui::PlaceFormPage),
// and cuts a line that is wider.
void CheckGamertagTexts()
{
    using namespace dash::profile_creation;
    constexpr float FORM_PAGE_LINE_WIDTH = 480 - 2 * 12;
    std::string texts;
    size_t longest = 0;
    for (const char *typed : {"", "ABCDEFGHIJKLMNOP", "Test-Pilot", "_pilot", "Pilot ", "Test  Pilot"}) {
        const std::string problem = GetFieldProblem(FieldKind::GAMERTAG, typed);
        longest = std::max(longest, problem.size());
        texts += problem + "\n";
    }
    Check("the longest field check is the one of its characters, 49 characters",
          longest == std::string("GAMERTAG: LETTERS, DIGITS, SPACE, UNDERSCORE ONLY").size() && longest == 49);
    Check("which fits a form page's line at 7 units a character", static_cast<float>(longest) * TEST_CHARACTER_WIDTH <= FORM_PAGE_LINE_WIDTH);
    // Every text of the tab and its dialogs that names the gamertag.
    texts += std::string(dash::live_profiles::HEADING) + "\n" + dash::live_friends::HEADING_PATTERN + "\n" + dash::live_friends::DELETE_BUTTON + "\n";
    texts += dash::live_profiles::ListProfileFacts(dash::live_profiles::Profile{}, {}).front().label + "\n";
    texts += dash::live_friends::DescribeFailure(dash::live_friends::Change::REQUEST, xodk::live::Result::NOT_IN_LIST, 0, "") + "\n";
    texts += dash::live_friends::DescribeFailure(dash::live_friends::Change::REQUEST, xodk::live::Result::INVALID_ARGUMENT, 0, "") + "\n";
    texts += DescribeOutcome(Request::CREATION, Outcome::SERVICE_REFUSED, CODE_GAMERTAG_TAKEN, "") + "\n";
    texts += DescribeOutcome(Request::CREATION, Outcome::SERVICE_REFUSED, CODE_GAMERTAG_NOT_ALLOWED, "") + "\n";
    texts += DescribeOutcome(Request::RECOVERY_KEY_REQUEST, Outcome::FIELD_REFUSED, 0, "") + "\n";
    Check("the texts that name the gamertag, each in one word", texts,
          "GAMERTAG NEEDED\nGAMERTAG: MAX 15 CHARACTERS\nGAMERTAG: LETTERS, DIGITS, SPACE, UNDERSCORE ONLY\nGAMERTAG: START WITH A LETTER OR DIGIT\n"
          "GAMERTAG: NO SPACE AT THE END\nGAMERTAG: NO DOUBLE SPACE\nREGISTERED GAMERTAGS\nGAMERTAG: %s\nDELETE GAMERTAG\nGAMERTAG\n"
          "UNKNOWN GAMERTAG\nOWN GAMERTAG\nGAMERTAG TAKEN\nGAMERTAG NOT ALLOWED\nGAMERTAG NOT VALID\n");
}

// A question or a notice over the profile dialog stands in the middle of the screen and dims all of it; over a tab,
// in the tab's panel.
void CheckQuestionArea()
{
    using namespace dash::live_friends;
    for (float screenWidth : {640.0f, 854.0f}) {
        const std::string width = std::to_string(static_cast<int>(screenWidth)) + " wide: ";
        const Box screen{0, 0, screenWidth, 480};
        // The tab's panel, right of the console card: 214 to 632 at 640 units, 276 to 846 at 854.
        const Box tabPanel = screenWidth < 700 ? Box{214, 160, 418, 288} : Box{276, 160, 570, 288};
        Box over = GetQuestionArea(true, screen, tabPanel);
        Check(width + "over the profile dialog the area is the screen", over.x == 0 && over.y == 0 && over.width == screenWidth && over.height == 480);
        Check(width + "so the notice's middle is the screen's", over.x + over.width / 2 == screenWidth / 2 && over.y + over.height / 2 == 240);
        Layout layout = PlaceDialog(screenWidth, 108, 442, 22);
        Check(width + "and the whole profile dialog is dimmed", over.x <= layout.frame.x && over.y <= layout.frame.y &&
                                                                     over.x + over.width >= layout.frame.x + layout.frame.width &&
                                                                     over.y + over.height >= layout.frame.y + layout.frame.height);
        Box tab = GetQuestionArea(false, screen, tabPanel);
        Check(width + "over a tab the area is the tab's panel", tab.x == tabPanel.x && tab.y == tabPanel.y && tab.width == tabPanel.width &&
                                                                    tab.height == tabPanel.height);
        Check(width + "whose middle is right of the screen's", tab.x + tab.width / 2 > screenWidth / 2);
    }
}

// The dialog at both screen widths: the same size in the middle, its panes inside it, and the texts with room.
void CheckProfileDialogLayout()
{
    using namespace dash::live_friends;
    Layout narrow = PlaceDialog(640, 108, 442, 22);
    Check("640 wide: the dialog", narrow.frame.x == 12 && narrow.frame.width == 616 && narrow.frame.y == 125 && narrow.frame.height == 300);
    Check("640 wide: the panes", narrow.profile.x == 20 && narrow.profile.width == 238 && narrow.friends.x == 264 && narrow.friends.width == 356);
    Check("640 wide: a row's text beside two actions", narrow.rowTextWidth == 180);
    Check("640 wide: everything fits", DescribeLayoutFit(640), "fits");
    Layout wide = PlaceDialog(854, 108, 442, 22);
    Check("854 wide: the dialog", wide.frame.x == 119 && wide.frame.width == 616);
    Check("854 wide: the panes are as wide as at 640", wide.profile.width == 238 && wide.friends.x == 371 && wide.friends.width == 356);
    Check("854 wide: everything fits", DescribeLayoutFit(854), "fits");
    Check("the panes stand under the title, down to the frame's foot",
          narrow.profile.y == 155 && narrow.profile.height == 262 && narrow.friends.y == 155 && narrow.friends.height == 262);
}

// --- The messages (live_messages.hpp)

constexpr uint64_t MINUTE = 60ULL * 10'000'000;
constexpr uint64_t DAY = 24 * 60 * MINUTE;
// 30 December 2026 14:02 UTC, counted in 100 ns from 1601.
constexpr uint64_t AFTERNOON = 13'443'112'920ULL * 10'000'000;

dash::live_messages::Line MakeLine(uint64_t user, const char *gamertag, uint64_t time, const char *text, bool own = false, bool unread = false)
{
    dash::live_messages::Line line;
    line.user = user;
    line.gamertag = gamertag;
    line.sentTime = time;
    line.text = text;
    line.own = own;
    line.unread = unread;
    return line;
}

// What a line, its state and a time read as.
void CheckMessageTexts()
{
    using namespace dash::live_messages;
    Line line = MakeLine(1, "WingMate", AFTERNOON, "See you at 8?");
    Check("a text reads as written", DescribeLine(line), "See you at 8?");
    line.textState = TextState::WAITING;
    Check("one that is not fetched yet", DescribeLine(line), "LOADING...");
    line.textState = TextState::FAILED;
    Check("one that could not be fetched", DescribeLine(line), "NOT LOADED");
    line.kind = Kind::VOICE;
    Check("a voice message", DescribeLine(line), "VOICE MESSAGE");
    line.kind = Kind::OTHER;
    Check("another title's message", DescribeLine(line), "MESSAGE FOR ANOTHER TITLE");
    line.kind = Kind::INVITE;
    line.titleName = "Neon Alley";
    Check("an invitation", DescribeLine(line), "INVITES YOU TO PLAY NEON ALLEY");
    line.kind = Kind::ENDED_INVITE;
    Check("one that is over", DescribeLine(line), "INVITED YOU TO PLAY NEON ALLEY");
    line.kind = Kind::FRIEND_REQUEST;
    Check("a friend request", DescribeLine(line), "FRIEND REQUEST");
    Check("a time of today", FormatTime(AFTERNOON, AFTERNOON + 3 * MINUTE, 0), "14:02");
    Check("a time of another day", FormatTime(AFTERNOON, AFTERNOON + DAY, 0), "30 DEC 14:02");
    Check("a time zone behind UTC", FormatTime(AFTERNOON, AFTERNOON, -5 * 60), "09:02");
    Check("a time zone in which it is the next day", FormatTime(AFTERNOON, AFTERNOON + DAY, 10 * 60), "31 DEC 00:02");
    Check("a leap day", FormatTime(AFTERNOON - 1035 * DAY, AFTERNOON, 0), "29 FEB 14:02");
    Check("no time", FormatTime(0, AFTERNOON, 0), "");
    Line own = MakeLine(1, "WingMate", AFTERNOON, "Yes", true);
    Check("a sent message has its time under it", DescribeState(own, AFTERNOON, 0), "14:02");
    own.delivery = Delivery::SENDING;
    Check("one on its way", DescribeState(own, AFTERNOON, 0), "SENDING...");
    own.delivery = Delivery::FAILED;
    Check("one that failed", DescribeState(own, AFTERNOON, 0), "NOT SENT");
    Check("the toast for one message", FormatArrivals({"WingMate"}), "MESSAGE FROM WINGMATE");
    Check("for two of one user", FormatArrivals({"WingMate", "WingMate"}), "2 MESSAGES FROM WINGMATE");
    Check("for two users'", FormatArrivals({"WingMate", "RedLeader"}), "2 MESSAGES");
    Check("for none", FormatArrivals({}), "");
    Check("recipients the service refused", FormatRefused({"WingMate", "RedLeader"}), "NOT SENT TO WINGMATE, REDLEADER");
}

// The INBOX tab's rows and a chat's lines from one list of lines.
void CheckInbox()
{
    using namespace dash::live_messages;
    const std::vector<Line> lines{MakeLine(2, "RedLeader", AFTERNOON + 2 * MINUTE, "Two\nlines", false, true),
                                  MakeLine(1, "WingMate", AFTERNOON, "Hello", false, true),
                                  MakeLine(1, "WingMate", AFTERNOON + 3 * MINUTE, "Hi", true), MakeLine(1, "WingMate", AFTERNOON + MINUTE, "There?")};
    std::string rows;
    for (const Conversation &row : ListConversations(lines))
        rows += row.gamertag + ": " + row.preview + " (" + std::to_string(row.unreadCount) + ")|";
    Check("a row a user, the newest first, with its last line", rows, "WingMate: YOU: Hi (1)|RedLeader: Two lines (1)|");
    std::string chat;
    for (size_t index : ListChat(lines, 1))
        chat += lines[index].text + "|";
    Check("a chat has the user's lines, the oldest first", chat, "Hello|There?|Hi|");
    Check("the tab counts the unread", FormatInboxTab(CountUnread(lines)), "INBOX (2)");
    Check("and names none", FormatInboxTab(0), "INBOX");
    Check("no lines, no rows", ListConversations({}).empty());
}

// The chat's highlight, and what its buttons do on a line.
void CheckChatFocus()
{
    using namespace dash::live_messages;
    using dash::live_profiles::Direction;
    std::vector<Line> lines{MakeLine(1, "WingMate", 1, "a"), MakeLine(1, "WingMate", 2, "b")};
    std::vector<size_t> chat = ListChat(lines, 1);
    ChatFocus focus = PlaceChatFocus(lines, chat);
    Check("a chat opens on WRITE MESSAGE", focus.row == 2);
    MoveChatFocus(focus, Direction::DOWN, 2);
    Check("where down stays", focus.row == 2);
    MoveChatFocus(focus, Direction::UP, 2);
    Check("up goes to the newest line", focus.row == 1);
    Check("a new line leaves the highlight on its own", KeepChatFocus(focus, 2, 3).row == 1);
    Check("WRITE MESSAGE stays under the new line", KeepChatFocus(ChatFocus{2}, 2, 3).row == 3);
    Check("a chat that lost its lines is left on WRITE MESSAGE", KeepChatFocus(focus, 2, 0).row == 0);
    lines[0].kind = Kind::INVITE;
    Check("an invitation is where a chat opens", PlaceChatFocus(lines, chat).row == 0);
    Check("A accepts it, X declines it",
          std::string(GetLineActionLabel(GetLineAction(lines[0]))) + " " + GetRemoveLabel(lines[0]), "ACCEPT DECLINE");
    Check("a received text can be deleted", GetLineAction(lines[1]) == LineAction::NONE && std::string(GetRemoveLabel(lines[1])) == "DELETE");
    Line own = MakeLine(1, "WingMate", 3, "c", true);
    own.delivery = Delivery::SENDING;
    Check("one on its way takes nothing", GetLineAction(own) == LineAction::NONE && GetRemoveLabel(own) == nullptr);
    own.delivery = Delivery::FAILED;
    Check("one that failed is sent again", GetLineActionLabel(GetLineAction(own)), "SEND AGAIN");
}

// The page that writes to several friends.
void CheckCompose()
{
    using namespace dash::live_messages;
    using dash::live_profiles::Direction;
    Compose compose = OpenCompose({Recipient{2, "wingmate"}, Recipient{3, "Bandit"}, Recipient{1, "RedLeader"}}, {});
    Check("the friends are sorted by name", compose.recipients[0].gamertag + compose.recipients[1].gamertag + compose.recipients[2].gamertag,
          "BanditRedLeaderwingmate");
    Check("nobody is ticked", GetComposeProblem(compose), "NO FRIEND SELECTED");
    Check("and the heading names nobody", FormatRecipients(compose), "TO");
    compose.recipients[0].ticked = true;
    Check("a message is needed", GetComposeProblem(compose), "NO MESSAGE WRITTEN");
    compose.text = "  \n";
    Check("of more than white space", GetComposeProblem(compose), "NO MESSAGE WRITTEN");
    compose.text = "caf\xC3\xA9";
    Check("then it can be sent", GetComposeProblem(compose), "");
    Check("its length counts characters", FormatTextLength(compose.text), "4 / 255");
    Check("one friend is named", FormatRecipients(compose), "TO BANDIT");
    compose.recipients[2].ticked = true;
    Check("several are counted", FormatRecipients(compose), "TO 2 FRIENDS");
    Check("and listed", ListTicked(compose) == std::vector<uint64_t>{3, 2});
    MoveComposeFocus(compose, Direction::DOWN);
    MoveComposeFocus(compose, Direction::RIGHT);
    Check("right goes to the message", compose.area == ComposeArea::TEXT && compose.row == 1);
    MoveComposeFocus(compose, Direction::DOWN);
    Check("down to SEND", compose.area == ComposeArea::SEND);
    MoveComposeFocus(compose, Direction::LEFT);
    Check("left back to the row it left", compose.area == ComposeArea::RECIPIENT && compose.row == 1);
    const std::array<uint64_t, 1> ticked{1};
    compose = OpenCompose({Recipient{2, "wingmate"}, Recipient{1, "RedLeader"}}, ticked);
    Check("a friend chosen before opens the page on the message", compose.area == ComposeArea::TEXT && FormatRecipients(compose) == "TO REDLEADER");
}

// The sent messages' file: what goes in comes out, and what is old or nobody's goes.
void CheckSentMessages()
{
    using namespace dash::live_messages;
    std::vector<SentMessage> sent{SentMessage{0x9000000000000001, 5, "WingMate", AFTERNOON, "Say \"hi\"\nto \xC3\xA9"},
                                  SentMessage{2, 5, "WingMate", AFTERNOON - 8 * DAY, "old"}};
    std::vector<SentMessage> read = ReadSent(WriteSent(sent));
    Check("both are read back", read.size() == 2 && read[0].sender == sent[0].sender && read[0].text == sent[0].text && read[0].sentTime == AFTERNOON);
    Check("a file that is no JSON gives nothing", ReadSent("{").empty() && ReadSent("").empty() && ReadSent("[1,{}]").empty());
    Check("a message older than a week goes", PruneSent(sent, AFTERNOON) && sent.size() == 1);
    Check("and nothing else", !PruneSent(sent, AFTERNOON));
    for (size_t count = 0; count < MOST_SENT + 2; count++)
        sent.push_back(SentMessage{2, 5, "WingMate", AFTERNOON + count, std::to_string(count)});
    Check("a sender keeps its newest", PruneSent(sent, AFTERNOON) && sent.size() == MOST_SENT + 1 && sent[1].text == "2");
    dash::live_profiles::Profile profile;
    profile.id = 2;
    Check("a deleted gamertag's go with it", DropDeletedSenders(sent, {profile}) && sent.size() == MOST_SENT);
}

int main()
{
    CheckFriendRows();
    CheckFriendsAvailability();
    CheckFriendsSession();
    CheckFriendsFocus();
    CheckStayFocus();
    CheckLoginAtStart();
    CheckArrivals();
    CheckMessageTexts();
    CheckInbox();
    CheckChatFocus();
    CheckCompose();
    CheckSentMessages();
    CheckFriendsFailures();
    CheckProfileDialogLayout();
    CheckFriendTitles();
    CheckPlayingFit();
    CheckQuestionArea();
    CheckGamertagTexts();
    CheckProfileRecoverySteps();
    CheckProfileCreationSteps();
    CheckRegistrationEndpoints();
    CheckProfilePageRules();
    CheckProfileCreationTexts();
    CheckProfileCreationOutcomes();
    CheckRegistrationRequestOutcomes();
    CheckProfileFailureNotices();
    CheckProfileRows();
    CheckServiceProfiles();
    CheckLiveAvailability();
    CheckLiveSplit();
    CheckConsoleAccount();
    CheckConsoleRegistration();
    CheckProfileSelection();
    CheckProfileActions();
    CheckRegistrationButtons();
    CheckProfileDetails();
    CheckTitleFolders();
    CheckTitlePaths();
    CheckDriveTitleFolder();
    CheckDeployFolderSizes();
    CheckPictureScaling();
    CheckFolderXbe();
    CheckTitleScan();
    CheckTitleChanges();
    CheckPictureSlots();
    CheckTitlesReply();
    CheckAvailability();
    CheckDeleteRule();
    CheckExtensions();
    CheckDebuggerAddress();
    CheckDebuggerLine();
    CheckDebuggerTransports();
    CheckExtensionStatus();
    CheckFtpPassiveSettings();
    CheckLiveServiceLines();
    CheckLiveServiceChoice();
    CheckOxosVersion();
    std::printf("xodk_dash_host: %d failed\n", failures);
    return failures;
}
