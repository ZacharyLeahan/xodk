// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The dash's settings, xodk_dash.ini beside its XBE (D:\xodk_dash.ini): the title folders the TITLES tab lists and which
// of them XODK's deploy tool puts development builds in. An INI file read with XODK's INI documents, its keys before any
// section; other names are ignored.
//
//     title_folder1 = E:\XODK-DEV            folders of titles, each title in a folder of its own (its XBEs and data) or
//     title_folder2 = F:\Games               an XBE directly in the folder, listed in their numbers' order
//     deploy_folder = title_folder1          the one deploys go to (its name, or its path)
//     ftp_passive_ports = 12200-12231        the FTP server's passive data ports (default: any free one)
//     ftp_passive_address = 127.0.0.1        the address its PASV replies name (default: the console's own)
//     live_service1 = "My Service",192.0.2.10,192.0.2.11,example.net    an Xbox Live service of the XBOX LIVE tab:
//                                            its name, its DNS servers (the second may be left out), the domain of its
//                                            profiles and the title ID, version and regions it is told (may be left
//                                            out), listed in their numbers' order (up to
//                                            live_service16; live_services.hpp)
//     stay_logged_in = TestPilot@example.net,WingMate@example.org    the gamertags the dash logs in as it starts, each
//                                            with its domain, one a service: the active service's is logged in
//
// The two FTP settings are for a console behind NAT, as xemu's: `xodk xemu setup` writes them, and xemu forwards those
// ports from the PC one to one, so a PC's FTP client in passive mode reaches the data port at localhost.
//
// Without title folders, dev_folder (the first versions' name) is title_folder1, else E:\XODK-DEV; without
// deploy_folder, deploys go to title_folder1; without live_service lines, the services are the three the default file
// lists. The dash writes the file with the defaults when there is none.

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <xodk/runtime/files/ini.hpp>
#include "live_services.hpp"

namespace dash::settings {

inline constexpr const char *SETTINGS_PATH = "D:\\xodk_dash.ini";
inline constexpr const char *DEFAULT_DEV_FOLDER = "E:\\XODK-DEV";
inline constexpr int MOST_TITLE_FOLDERS = 16;

struct DashSettings {
    std::vector<std::string> titleFolders;  // drive paths without a closing backslash, "E:\XODK-DEV" ("E:" for a drive), in order
    std::vector<int> titleFolderNumbers;    // each one's number in the file (title_folder2: 2), 0 for dev_folder's
    size_t deployIndex = 0;                 // the one in titleFolders deploys go to
    std::string devFolder;                  // that one's path
    uint16_t ftpPassiveFirstPort = 0;       // ftp_passive_ports: the first and last passive data port, 0 for any free one
    uint16_t ftpPassiveLastPort = 0;
    std::string ftpPassiveAddress;          // ftp_passive_address (four numbers), empty for the console's own address
    std::vector<live_services::Service> liveServices;  // the live_service lines in their numbers' order
    bool liveServicesListed = false;        // the file has a live_service line, good or bad: the built-in ones are not added
    std::vector<std::string> stayLoggedIn;  // stay_logged_in: the gamertags logged in at the start, each "TestPilot@example.net"
    std::vector<std::string> problems;      // the lines that were ignored and why, for the activity log

    // Whether folder (as titleFolders holds it) is the deploy folder.
    [[nodiscard]] bool IsDeployFolder(const std::string &folder) const;
};

// The settings: the settings file as it was read first (written with the defaults when there was none), with the deploy
// folder as SetDeployFolder last set it. A copy: any thread may ask.
[[nodiscard]] DashSettings Get();

// A number that changes each time the settings a screen lists do (SetDeployFolder): a screen keeps what it made from them until it changes.
[[nodiscard]] uint32_t GetRevision();

// Makes folder (one of the title folders) the deploy folder, in the settings file (deploy_folder = title_folderN, every
// other line kept) and at once. Empty when done, else why not.
[[nodiscard]] std::string SetDeployFolder(const std::string &folder);

// Sets the gamertags that are logged in as the dash starts (each as live_profiles::FormatAddress writes it), in the
// settings file (every other line kept) and at once. Empty when done, else why not.
[[nodiscard]] std::string SetStayLoggedIn(const std::vector<std::string> &gamertags);

// The settings a settings file gives (the defaults for what it does not say).
[[nodiscard]] DashSettings Parse(const xodk::runtime::files::ini::Document &file);

// A drive path as the FTP server names it: "E:\XODK-DEV" is "/E/XODK-DEV".
[[nodiscard]] std::string ToFtpPath(const std::string &drivePath);

// Whether two drive paths name the same folder (letters in any case, closing backslashes ignored).
[[nodiscard]] bool IsSameFolder(const std::string &first, const std::string &second);

}  // namespace dash::settings
