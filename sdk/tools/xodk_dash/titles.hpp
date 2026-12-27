// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The titles the dash starts: those in the title folders (dash_settings.hpp). A title is a folder with its XBEs and
// data, or an XBE that lies directly in a title folder (a drive's top folder holds the dashboard's), which has no folder
// of its own. A folder with no XBE of its own (a drive's top folder holds many) is a subfolder: what is in it is read
// only when it is opened, one level at a time, so a title folder as big as a whole drive is never searched whole. In
// each folder the titles' folders come first, then its own XBEs, each by name; a folder's XBEs stay together, by file
// name. Names come from the XBEs. A title folder that cannot be listed (no such drive, no such folder) is unavailable.
//
// Only a title's own folder is ever deleted, and only under the deploy folder (CheckDelete): never an XBE by itself, a
// title folder, a drive's top folder or anything in another title folder.

#pragma once

#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dash::titles {

struct InstalledTitle {
    std::string name;      // the name in the XBE's certificate, else the folder's name (the file's without a folder)
    std::string certificateName;  // the name in the XBE's certificate, empty when it names none
    uint32_t titleId;      // the title ID in the XBE's certificate, which an Xbox Live service names the title by; 0 when
                           // the file could not be read as an XBE
    std::string folder;    // the title's folder's own name, "demo"; empty when it has no folder of its own
    std::string file;      // the XBE's file name, "default.xbe"
    std::string path;      // the XBE, "E:\XODK-DEV\demo\default.xbe"
    std::string location;  // the title folder it is in, "E:\XODK-DEV"
    std::string parent;    // the folder its folder is in (or the XBE itself, without one): location, or a subfolder of it
    bool inDeployFolder;   // location is the deploy folder
    bool ownsFolder;       // the XBE is in a folder of the title's own; false directly in a title folder or a subfolder
    uint64_t bytes;        // everything in the title's folder (measured in the deploy folder only, else 0); without a
                           // folder of its own, the XBE's size
    time_t deployed;       // when the XBE was last written (UTC)
};

// A folder with no XBE of its own, under a title folder.
struct Subfolder {
    std::string name;      // its own name, "Racing"
    std::string path;      // "E:\Games\Racing"
    std::string parent;    // the folder it is in, "E:\Games"
    std::string location;  // the title folder it is under
    bool inDeployFolder;
};

// A folder that was read, under a title folder: a folder can be under two (E: and E:\Games), each read as it is opened
// there.
struct ListedFolder {
    std::string path;
    std::string location;
    bool available;        // it could be listed; false when its drive or the folder is not there, or it cannot be read
};

// What the title folders hold, as far as it was read: the titles, the subfolders, and the folders that were read (each
// title folder and every opened subfolder).
struct TitleList {
    std::vector<InstalledTitle> titles;
    std::vector<Subfolder> subfolders;
    std::vector<ListedFolder> listedFolders;
};

// --- The list's rules, which read no files themselves (title_list.cpp)

// One entry of a folder, as the list is made from it.
struct FolderEntry {
    std::string name;
    bool isDirectory;
    uint64_t size;   // a file's, in bytes
    time_t written;  // when it was last written (UTC)
};

// What an XBE's certificate says of its title.
struct Certificate {
    std::string name;      // empty when it names none
    uint32_t titleId = 0;  // 0 when the file could not be read as an XBE
};

// How the list reads the disk: the dash's through XODK's storage (titles.cpp), a test's from what it made up.
struct Disk {
    // The entries of folder; false when it cannot be listed (no such drive or folder, or a read that failed).
    std::function<bool(const std::string &folder, std::vector<FolderEntry> *entries)> listFolder;
    // The name and the title ID in an XBE's certificate, from one read of the XBE.
    std::function<Certificate(const std::string &xbe)> readCertificate;
    // Everything in folder and its subfolders, in bytes.
    std::function<uint64_t(const std::string &folder)> measureFolder;
};

// name in folder: "E:\Games" and "Kart" give "E:\Games\Kart"; a drive's top folder, "E:" or "E:\", gives "E:\Kart".
[[nodiscard]] std::string JoinPath(const std::string &folder, const std::string &name);

// A title folder as the screen names it: a drive's top folder with its backslash ("E:" is "E:\"), any other as it is.
[[nodiscard]] std::string FormatTitleFolder(const std::string &folder);

// The name of the XBE at path when its certificate names none: its folder's, or in a drive's top folder its file's.
[[nodiscard]] std::string GetFallbackName(const std::string &path);

// Reads what folder (a title folder, or a subfolder under location) holds through disk and adds it to list: its folders
// with XBEs as titles, the others as subfolders, its own XBEs as titles without a folder. Only folder and the folders
// directly in it are read; in the deploy folder each title's folder is measured, never folder itself.
void ListFolder(const Disk &disk, const std::string &folder, const std::string &location, bool deployFolder, TitleList *list);

// Whether list read folder's contents under the title folder location.
[[nodiscard]] bool IsListed(const TitleList &list, const std::string &location, const std::string &folder);

// Whether the title folder location could be listed when list was read (true when list did not read it).
[[nodiscard]] bool IsAvailable(const TitleList &list, const std::string &location);

// The certificate's name of the first title in list whose title ID is titleId, for naming the title a friend is in
// (live_friends.hpp); empty when list has no such title with a name, and for titleId 0. The list holds the folders
// that were read: every title folder, and the subfolders that were opened.
[[nodiscard]] std::string_view FindTitleName(const TitleList &list, uint32_t titleId);

// The title's own folder, "E:\XODK-DEV\demo"; empty when it has none.
[[nodiscard]] std::string GetOwnFolder(const InstalledTitle &title);

// Whether the dash may delete a title, which is always its whole folder.
enum class DeleteAnswer : uint8_t {
    FOLDER,                // yes: its own folder, under the deploy folder
    NOT_IN_DEPLOY_FOLDER,  // it is in another title folder: the user's own titles
    NO_OWN_FOLDER,         // an XBE directly in a title folder or a subfolder: its folder is not the title's
    TITLE_FOLDER,          // its folder is itself one of titleFolders
    DRIVE,                 // its folder is a drive's top folder
};

[[nodiscard]] DeleteAnswer CheckDelete(const InstalledTitle &title, const std::vector<std::string> &titleFolders);

// Why not, as the screen says it; empty for FOLDER.
[[nodiscard]] const char *DescribeDeleteAnswer(DeleteAnswer answer);

// --- The console's titles (titles.cpp)

// ListFolder on the console's disk.
void ListFolder(const std::string &folder, const std::string &location, bool deployFolder, TitleList *list);

// Every title folder's titles and subfolders, in the folders' order; a subfolder that isOpen (its title folder, its path)
// says is open is read too, and so on down.
[[nodiscard]] TitleList FindTitles(const std::function<bool(const std::string &location, const std::string &path)> &isOpen);

// The list the main thread found last, for the FTP server (SITE TITLES); Publish is the main thread's.
void Publish(const TitleList &list);
[[nodiscard]] TitleList GetPublished();

// The name of the XBE at path: its certificate's, else GetFallbackName's.
[[nodiscard]] std::string ReadTitleName(const std::string &path);

}  // namespace dash::titles
