// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Saves the way the dashboard keeps them, so its memory screen lists them under the title's name and can delete them:
//
//     E:\UDATA\<title ID>\                the title's folder: eight lower-case hexadecimal digits (title::GetTitleId)
//         TitleMeta.xbx                   "TitleName=<the title's name>" (title::GetTitleName)
//         TitleImage.xbx                  the title image, as the title's XBE holds it (XODK_TITLE_IMAGE in its Makefile)
//         SaveImage.xbx                   the save image (XODK_SAVE_IMAGE), shown beside each save without one of its own
//         <save folder>\                  one per save, named from the save's name
//             SaveMeta.xbx                "Name=<the save's name>", what the dashboard shows for the save
//             ...                         the title's own files
//
// On a memory unit (console/memory_units.hpp) the title's folder is at the top of its drive, "H:\<title ID>\", with the
// same files: the calls take the drive the save is on, E: when none is given.
//
// The .xbx files are UTF-16 text with a byte order mark, one "key=value" line each. Any title's name is read from its
// TitleMeta.xbx by its ID (ReadTitleName), for a dashboard that names the titles other consoles' users are in. SDL's SDL_GetPrefPath and
// SDL_OpenUserStorage give the save named by their application argument. The C API is <xodk/console/saves.h>.
//
//     std::string folder;
//     if (saves::OpenSave("Profile", &folder) == saves::SaveResult::SUCCESS)
//         std::ofstream(folder + "profile.bin", std::ios::binary).write(data, size);

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xodk::console::saves {

// The folder every title's saves are in, and the one with the data titles keep for themselves.
inline constexpr const char *USER_DATA_FOLDER = "E:\\UDATA\\";
inline constexpr const char *TITLE_DATA_FOLDER = "E:\\TDATA\\";

// The drive saves are on unless a call names another.
inline constexpr char USER_DRIVE = 'E';

// The longest name a save folder can have on FATX; longer save names are shortened for the folder (not in SaveMeta.xbx).
inline constexpr size_t SAVE_FOLDER_CHARACTERS = 42;

enum class SaveResult : uint8_t {
    SUCCESS,
    NO_USER_DRIVE,  // the drive is not mapped (a memory unit that is not mounted), and for E: could not be mapped either
    INVALID_NAME,   // the save's name is empty
    WRITE_FAILED,   // a folder or a .xbx file could not be written (the disk is full or failing)
    READ_FAILED,    // the title's folder could not be listed
    NOT_FOUND,      // the title has no save of that name
};

[[nodiscard]] const char *DescribeSaveResult(SaveResult result);

// Makes the running title's folder on drive (E:\UDATA\<title ID>\) and its TitleMeta.xbx, rewriting that when the title's name
// changed, and puts the folder's path, with its closing backslash, in path. Maps E: first if a title unmapped it. The
// first call of a run also puts the title's pictures there as TitleImage.xbx and SaveImage.xbx, read from the title's
// XBE (two file reads, and two writes when the folder is new or the pictures changed); a save that needs a picture of
// its own writes a SaveImage.xbx into its folder. On a memory unit the pictures are written with a new title folder.
[[nodiscard]] SaveResult PrepareTitleFolder(std::string *path, char drive = USER_DRIVE);

// Opens the save called name (UTF-8): its folder in the title's folder, made with its SaveMeta.xbx when it is new. path
// gets the folder's path with its closing backslash, where the title reads and writes the save's files.
[[nodiscard]] SaveResult OpenSave(std::string_view name, std::string *path, char drive = USER_DRIVE);

// One of the title's saves.
struct Save {
    std::string name;  // from its SaveMeta.xbx, in UTF-8
    std::string path;  // its folder, with the closing backslash
};

// The running title's saves, in the order the file system keeps them; folders without a readable SaveMeta.xbx are left
// out. saves is replaced; on failure it is left empty.
[[nodiscard]] SaveResult ListSaves(std::vector<Save> *saves, char drive = USER_DRIVE);

// Deletes the save called name (UTF-8): its folder and everything in it, as the dashboard's memory screen does.
// NOT_FOUND when the title has no such save, WRITE_FAILED when something in it could not be removed (what was removed
// stays removed).
[[nodiscard]] SaveResult DeleteSave(std::string_view name, char drive = USER_DRIVE);

// --- Any title's name

// The title's name in the bytes of a TitleMeta.xbx, as UTF-8: UTF-16 text, little-endian, with or without a byte
// order mark, in lines that end with CR, LF or both. A file can name the title once, or once per language in
// sections ("[default]", "[EN]", ...): the name is the "TitleName=" line of the section [default], else the first one
// before any section, else the first one in the file. Keys and section names are compared without regard to case. A
// name longer than title::TITLE_NAME_CHARACTERS UTF-16 units (what an XBE's certificate holds) is cut there; an
// unpaired surrogate becomes U+FFFD. False, with name left as it is, when the file has no such line or its name is
// empty.
[[nodiscard]] bool ParseTitleName(std::span<const std::byte> file, std::string *name);

// The name of the title with an ID, from the saved data this console holds of it: the TitleMeta.xbx in its folder
// under E:\UDATA, else the one under E:\TDATA. A title that has kept data on the console has one; a title that never
// ran here has none (false, with name left as it is). Reads at most 8 KB of one or two files: not a call for each
// frame.
[[nodiscard]] bool ReadTitleName(uint32_t titleId, std::string *name);

}  // namespace xodk::console::saves
