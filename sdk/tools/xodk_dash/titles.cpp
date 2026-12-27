// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title list on the console (titles.hpp): the disk read through XODK's storage, each XBE named from its certificate
// and given its title ID (xodk::title::ReadXbeTitle), and the list the FTP server answers SITE TITLES from.

#include "titles.hpp"

#include <mutex>
#include <xodk.hpp>
#include "dash_settings.hpp"

namespace dash::titles {

namespace {

namespace storage = xodk::console::storage;

// Everything in folder and its subfolders, in bytes.
uint64_t MeasureFolder(const std::string &folder)
{
    uint64_t bytes = 0;
    std::vector<storage::DirectoryEntry> entries;
    if (storage::ListDirectory(folder.c_str(), &entries) != storage::ListResult::SUCCESS)
        return 0;
    for (const storage::DirectoryEntry &entry : entries)
        bytes += entry.isDirectory ? MeasureFolder(JoinPath(folder, entry.name)) : entry.size;
    return bytes;
}

bool ListConsoleFolder(const std::string &folder, std::vector<FolderEntry> *entries)
{
    entries->clear();
    std::vector<storage::DirectoryEntry> found;
    // A drive's top folder is listed by its letter and colon, "E:", as any other folder by its path.
    if (storage::ListDirectory(folder.c_str(), &found) != storage::ListResult::SUCCESS)
        return false;
    for (const storage::DirectoryEntry &entry : found)
        entries->push_back(FolderEntry{entry.name, entry.isDirectory, entry.size, static_cast<time_t>(entry.lastWriteTime)});
    return true;
}

Certificate ReadCertificate(const std::string &xbe)
{
    xodk::title::XbeTitle title;
    if (!xodk::title::ReadXbeTitle(xbe.c_str(), &title))
        return Certificate{};
    return Certificate{title.name, title.id};
}

// The console's disk, as the list reads it.
const Disk CONSOLE_DISK{ListConsoleFolder, ReadCertificate, MeasureFolder};

std::mutex publishedLock;
TitleList published;

}  // namespace

void ListFolder(const std::string &folder, const std::string &location, bool deployFolder, TitleList *list)
{
    ListFolder(CONSOLE_DISK, folder, location, deployFolder, list);
}

TitleList FindTitles(const std::function<bool(const std::string &location, const std::string &path)> &isOpen)
{
    const settings::DashSettings dashSettings = settings::Get();
    TitleList list;
    for (const std::string &location : dashSettings.titleFolders) {
        bool deployFolder = dashSettings.IsDeployFolder(location);
        size_t firstSubfolder = list.subfolders.size();
        ListFolder(location, location, deployFolder, &list);
        // The open subfolders, and the open ones in them: the list grows while it is walked, so by index.
        for (size_t index = firstSubfolder; index < list.subfolders.size(); index++) {
            const Subfolder subfolder = list.subfolders[index];
            if (isOpen(location, subfolder.path))
                ListFolder(subfolder.path, location, deployFolder, &list);
        }
    }
    return list;
}

void Publish(const TitleList &list)
{
    std::lock_guard lock(publishedLock);
    published = list;
}

TitleList GetPublished()
{
    std::lock_guard lock(publishedLock);
    return published;
}

std::string ReadTitleName(const std::string &path)
{
    std::string certificateName = xodk::title::ReadTitleName(path.c_str());
    return certificateName.empty() ? GetFallbackName(path) : certificateName;
}

}  // namespace dash::titles
