// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title list's rules (titles.hpp): what a folder's entries make of it, the list's order, paths, and what the dash
// may delete. The disk is read through a Disk and nothing else, so it is tested on the PC (tests/xodk_dash_host).

#include "titles.hpp"

#include <algorithm>
#include <strings.h>
#include "dash_settings.hpp"

namespace dash::titles {

namespace {

bool IsXbe(const std::string &name)
{
    return name.size() >= 4 && strcasecmp(name.c_str() + name.size() - 4, ".xbe") == 0;
}

// Whether folder is a drive's top folder, "E:" or "E:\".
bool IsDrive(const std::string &folder)
{
    return folder.size() >= 2 && folder[1] == ':' && folder.find_first_not_of('\\', 2) == std::string::npos;
}

// Puts titles (one folder's) in the order the TITLES tab shows them: the titles with a folder of their own by folder
// name, a folder's XBEs together by file name, then the XBEs without one by file name; letters in either case alike.
void SortTitles(std::vector<InstalledTitle> &titles)
{
    std::sort(titles.begin(), titles.end(), [](const InstalledTitle &left, const InstalledTitle &right) {
        if (left.ownsFolder != right.ownsFolder)
            return left.ownsFolder;
        if (left.folder != right.folder)
            return strcasecmp(left.folder.c_str(), right.folder.c_str()) < 0;
        return strcasecmp(left.file.c_str(), right.file.c_str()) < 0;
    });
}

// The title the XBE entry in folderPath is: in its own folder folderName, or without one (folderName empty), in
// parent under location.
InstalledTitle MakeTitle(const Disk &disk, const FolderEntry &entry, const std::string &folderPath, const std::string &folderName,
                         const std::string &parent, const std::string &location, bool deployFolder)
{
    InstalledTitle title{};
    title.path = JoinPath(folderPath, entry.name);
    Certificate certificate = disk.readCertificate(title.path);
    title.certificateName = certificate.name;
    title.titleId = certificate.titleId;
    title.name = !title.certificateName.empty() ? title.certificateName : !folderName.empty() ? folderName : entry.name;
    title.folder = folderName;
    title.file = entry.name;
    title.location = location;
    title.parent = parent;
    title.inDeployFolder = deployFolder;
    title.ownsFolder = !folderName.empty();
    title.bytes = title.ownsFolder ? 0 : entry.size;
    title.deployed = entry.written;
    return title;
}

}  // namespace

std::string JoinPath(const std::string &folder, const std::string &name)
{
    if (!folder.empty() && folder.back() == '\\')
        return folder + name;
    return folder + "\\" + name;
}

std::string FormatTitleFolder(const std::string &folder)
{
    return folder.size() == 2 && folder[1] == ':' ? folder + "\\" : folder;
}

std::string GetFallbackName(const std::string &path)
{
    size_t fileStart = path.find_last_of('\\');
    if (fileStart == std::string::npos)
        return path;
    std::string folder = path.substr(0, fileStart);
    if (IsDrive(folder))
        return path.substr(fileStart + 1);
    size_t folderStart = folder.find_last_of('\\');
    return folderStart == std::string::npos ? folder : folder.substr(folderStart + 1);
}

void ListFolder(const Disk &disk, const std::string &folder, const std::string &location, bool deployFolder, TitleList *list)
{
    std::vector<FolderEntry> entries;
    bool available = disk.listFolder(folder, &entries);
    list->listedFolders.push_back(ListedFolder{folder, location, available});
    if (!available)
        return;
    std::vector<InstalledTitle> found;
    std::vector<Subfolder> subfolders;
    std::vector<FolderEntry> files;
    for (const FolderEntry &entry : entries) {
        // An XBE of the folder's own is a title without a folder: the folder is not the title's to measure or delete.
        if (!entry.isDirectory) {
            if (IsXbe(entry.name))
                found.push_back(MakeTitle(disk, entry, folder, "", folder, location, deployFolder));
            continue;
        }
        std::string folderPath = JoinPath(folder, entry.name);
        if (!disk.listFolder(folderPath, &files))
            continue;
        size_t firstTitle = found.size();
        for (const FolderEntry &file : files) {
            if (!file.isDirectory && IsXbe(file.name))
                found.push_back(MakeTitle(disk, file, folderPath, entry.name, folder, location, deployFolder));
        }
        bool hasTitle = found.size() > firstTitle;
        // A deploy folder's titles show their folder's size: the folder is walked once, however many XBEs it holds (a
        // port's folder of thousands of files with many test XBEs was walked once for each).
        if (hasTitle && deployFolder) {
            uint64_t bytes = disk.measureFolder(folderPath);
            for (size_t index = firstTitle; index < found.size(); index++)
                found[index].bytes = bytes;
        }
        if (!hasTitle)
            subfolders.push_back(Subfolder{entry.name, folderPath, folder, location, deployFolder});
    }
    SortTitles(found);
    std::sort(subfolders.begin(), subfolders.end(), [](const Subfolder &left, const Subfolder &right) {
        return strcasecmp(left.name.c_str(), right.name.c_str()) < 0;
    });
    list->titles.insert(list->titles.end(), found.begin(), found.end());
    list->subfolders.insert(list->subfolders.end(), subfolders.begin(), subfolders.end());
}

bool IsListed(const TitleList &list, const std::string &location, const std::string &folder)
{
    for (const ListedFolder &listed : list.listedFolders) {
        if (strcasecmp(listed.path.c_str(), folder.c_str()) == 0 && strcasecmp(listed.location.c_str(), location.c_str()) == 0)
            return true;
    }
    return false;
}

bool IsAvailable(const TitleList &list, const std::string &location)
{
    for (const ListedFolder &listed : list.listedFolders) {
        if (strcasecmp(listed.path.c_str(), location.c_str()) == 0 && strcasecmp(listed.location.c_str(), location.c_str()) == 0)
            return listed.available;
    }
    return true;
}

std::string_view FindTitleName(const TitleList &list, uint32_t titleId)
{
    if (titleId == 0)
        return {};
    for (const InstalledTitle &title : list.titles) {
        if (title.titleId == titleId && !title.certificateName.empty())
            return title.certificateName;
    }
    return {};
}

std::string GetOwnFolder(const InstalledTitle &title)
{
    return title.ownsFolder ? JoinPath(title.parent, title.folder) : "";
}

DeleteAnswer CheckDelete(const InstalledTitle &title, const std::vector<std::string> &titleFolders)
{
    if (!title.inDeployFolder)
        return DeleteAnswer::NOT_IN_DEPLOY_FOLDER;
    if (!title.ownsFolder || title.folder.empty())
        return DeleteAnswer::NO_OWN_FOLDER;
    std::string folder = GetOwnFolder(title);
    if (IsDrive(folder))
        return DeleteAnswer::DRIVE;
    for (const std::string &titleFolder : titleFolders) {
        if (settings::IsSameFolder(titleFolder, folder))
            return DeleteAnswer::TITLE_FOLDER;
    }
    return DeleteAnswer::FOLDER;
}

const char *DescribeDeleteAnswer(DeleteAnswer answer)
{
    switch (answer) {
    case DeleteAnswer::FOLDER:
        return "";
    case DeleteAnswer::NOT_IN_DEPLOY_FOLDER:
        return "ONLY THE DEPLOY TARGET'S TITLES CAN BE DELETED";
    case DeleteAnswer::NO_OWN_FOLDER:
        return "ONLY A TITLE'S OWN FOLDER CAN BE DELETED";
    case DeleteAnswer::TITLE_FOLDER:
        return "A TITLE FOLDER CANNOT BE DELETED";
    case DeleteAnswer::DRIVE:
        return "A DRIVE CANNOT BE DELETED";
    }
    return "";
}

}  // namespace dash::titles
