// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// xodk_dash.ini (dash_settings.hpp).

#include "dash_settings.hpp"

#include <atomic>
#include <mutex>
#include <xodk/runtime/files/ini.hpp>
#include "activity.hpp"

namespace dash::settings {

namespace ini = xodk::runtime::files::ini;

namespace {

constexpr const char *DEFAULT_FILE =
    "; XODK Dash settings\r\n"
    "; title_folder1, title_folder2, ...: folders of titles the TITLES tab lists, each title in a folder of its own (its\r\n"
    "; XBEs and data).\r\n"
    "; deploy_folder: the title folder XODK's deploy tool puts development builds in.\r\n"
    "; live_service1, live_service2, ...: the Xbox Live services the XBOX LIVE tab lists, each \"NAME\",PRIMARY_DNS,SECONDARY_DNS\r\n"
    "; and, where known, the domain of the service's profiles after them: \"NAME\",PRIMARY_DNS,SECONDARY_DNS,DOMAIN.\r\n"
    "; A service that knows XODK Dash by another title ID has it after the domain, with its version and regions:\r\n"
    "; \"NAME\",PRIMARY_DNS,SECONDARY_DNS,DOMAIN,TITLE_ID,VERSION,REGIONS.\r\n"
    "title_folder1 = E:\\XODK-DEV\r\n"
    "title_folder2 = C:\\\r\n"
    "title_folder3 = E:\\\r\n"
    "title_folder4 = F:\\\r\n"
    ";title_folder5 = G:\\\r\n"
    "deploy_folder = title_folder1\r\n"
    "live_service1 = \"XB LIVE\",152.42.145.249,1.1.1.1,xb.live\r\n"
    "live_service2 = \"Insignia\",46.101.64.175,1.1.1.1,insignia.live\r\n"
    "live_service3 = \"XODK Live\",3.150.193.238,1.1.1.1,team-assembly.com\r\n";

std::once_flag readOnce;
std::mutex settingsLock;
std::mutex fileLock;  // one change of the file at a time: the FTP server's threads and the main thread make them
DashSettings settings;
std::atomic<uint32_t> revision{0};  // counts the changes to settings after the first read

void Read()
{
    ini::Document file;
    ini::Result loaded = ini::Document::LoadFile(SETTINGS_PATH, &file);
    if (loaded != ini::Result::FILE_NOT_FOUND) {
        settings = Parse(file);
        for (const std::string &problem : settings.problems)
            Log(LogKind::WARNING, "%s: %s", SETTINGS_PATH, problem.c_str());
        return;
    }
    settings = Parse(ini::Document());
    // The dash's folder may be a disc: then the defaults stand without a file.
    if (ini::Document::ParseText(DEFAULT_FILE).SaveFile(SETTINGS_PATH) == ini::Result::SUCCESS)
        Log(LogKind::INFO, "wrote %s with the defaults", SETTINGS_PATH);
}

// Sets a key of the settings file, every other line kept; an empty value removes it. Empty when done, else why not.
std::string SaveValue(const char *key, const std::string &value)
{
    std::lock_guard lock(fileLock);
    ini::Document file;
    if (ini::Document::LoadFile(SETTINGS_PATH, &file) == ini::Result::READ_FAILED)
        return std::string(SETTINGS_PATH) + " could not be read";
    ini::Result result = ini::Result::SUCCESS;
    if (value.empty())
        static_cast<void>(file.RemoveKey("", key));
    else
        result = file.SetValue("", key, value);
    if (result == ini::Result::SUCCESS)
        result = file.SaveFile(SETTINGS_PATH);
    if (result != ini::Result::SUCCESS)
        return std::string(SETTINGS_PATH) + " could not be written: " + ini::DescribeResult(result);
    return "";
}

}  // namespace

DashSettings Get()
{
    std::call_once(readOnce, Read);
    std::lock_guard lock(settingsLock);
    return settings;
}

uint32_t GetRevision()
{
    return revision.load();
}

std::string SetDeployFolder(const std::string &folder)
{
    DashSettings now = Get();
    size_t index = 0;
    while (index < now.titleFolders.size() && !IsSameFolder(now.titleFolders[index], folder))
        index++;
    if (index == now.titleFolders.size())
        return "not a title folder: " + folder;
    // A file from the first versions names its one folder dev_folder: that is already the deploy folder.
    int number = now.titleFolderNumbers[index];
    if (number != 0) {
        if (std::string failure = SaveValue("deploy_folder", "title_folder" + std::to_string(number)); !failure.empty())
            return failure;
    }
    std::lock_guard lock(settingsLock);
    settings.deployIndex = index;
    settings.devFolder = settings.titleFolders[index];
    revision++;
    return "";
}

std::string SetStayLoggedIn(const std::vector<std::string> &gamertags)
{
    // The first read of the file comes before its first change.
    if (Get().stayLoggedIn == gamertags)
        return "";
    std::string list;
    for (const std::string &gamertag : gamertags)
        list += (list.empty() ? "" : ",") + gamertag;
    if (std::string failure = SaveValue("stay_logged_in", list); !failure.empty())
        return failure;
    std::lock_guard lock(settingsLock);
    settings.stayLoggedIn = gamertags;
    return "";
}

}  // namespace dash::settings
