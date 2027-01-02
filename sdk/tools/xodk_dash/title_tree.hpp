// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The TITLES tab's tree as rows: what the title list (titles.hpp) and the open folders make of it, which rows the
// list should read first, and which pictures the screen should hold. No drawing and no disk here, so it is tested on
// the PC (tests/xodk_dash_host); screen.cpp draws the rows.

#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>
#include "titles.hpp"

namespace dash::screen {

// The TITLES tab's tree as it shows now: each title folder, under an open one its folders (titles' and plain ones
// together, by name) and its own XBEs, under an open plain folder the same again, under an open title's folder its
// XBEs. A folder whose details are not read yet is a plain folder until they arrive; an open folder whose contents
// are not read yet has one row under it that says so.
enum class TitleNodeKind : uint8_t {
    TITLE_FOLDER,  // a title folder of xodk_dash.ini, "F:\Games"
    SUBFOLDER,     // a folder in it with no XBE of its own, "F:\Games\Racing", or one not read yet
    FOLDER,        // a title's folder, "F:\Games\Some Title"
    XBE,           // an XBE in that, or directly in a title folder or a plain folder
    LOADING,       // under an open folder whose contents are being read: nothing to select or open
};

struct TitleNode {
    TitleNodeKind kind = TitleNodeKind::SUBFOLDER;
    int depth = 0;      // 0 for a title folder
    std::string key;    // TitleNodeKey: the same node after the list changes
    std::string label;  // a title folder's path (titles::FormatTitleFolder), a folder's name, an XBE's file name
    int title = -1;     // the XBE (in TitleList::titles); for a title's folder its first XBE; -1 for the other folders and
                        // for an XBE whose certificate is not read yet
    bool open = false;  // a folder showing what is in it
    bool deploy = false;       // the deploy folder, or in it
    bool deletable = false;    // B deletes its title's folder (titles::CheckDelete): a title's folder under the deploy
                               // folder, or an XBE in one
    bool unavailable = false;  // a title folder that could not be listed: it does not open
    int count = 0;      // a title folder's titles read so far, a folder's XBEs
    std::string path;   // a folder's or an XBE's path as the console spells it
    std::string location;  // the title folder it is under (its own path for a title folder)
    int picture = -1;   // the XBE whose picture the row shows (in TitleList::titles): an XBE's own, a title's folder's
                        // titles::FindFolderXbe; -1 for the other rows
    titles::EntryRef entry;  // the list's entry the row shows; for a title folder its listed folder alone; none for a
                             // loading row and a title's XBEs
    uint32_t version = 0;    // the entry's ListedEntry::version when the node was made
    bool unread = false;     // the entry's details are not read yet
    bool loading = false;    // a title folder with names or details unread: count is of what was read so far
    bool hasFolders = false; // a title folder that holds folders
};

// The open folders, by their nodes' keys.
using OpenFolders = std::set<std::string>;

[[nodiscard]] std::vector<TitleNode> ListTitleNodes(const titles::TitleList &list, const OpenFolders &open);

// Makes node again from what the list has of it now, after an entry's details arrived: a row that shows an entry, or a
// title folder's count. The rows under it are not its business: when an open folder's contents change, the nodes are
// listed again (the caller counts that as a change of the tree).
void RefreshTitleNode(const titles::TitleList &list, const OpenFolders &open, TitleNode *node);

// A TitleNode's key: a title folder's is its path in lower case; a node under one adds '>' and its path from there
// ("e:\\games>racing\\kart"), so a folder under two title folders (E:\\ and E:\\Games) is two nodes.
[[nodiscard]] std::string TitleNodeKey(const std::string &location, const std::string &path = {});

// How many rows each way from the selected one count as near (the tab shows about one such page), how many pages
// beyond them are read ahead in the direction the selection moves, and how many rows each way keep their pictures.
inline constexpr int FOCUS_PAGE_ROWS = 16;
inline constexpr int FOCUS_PAGES_AHEAD = 2;
inline constexpr int PICTURE_ROWS = 32;

// What the list should read first for the rows around nodes[selected] (titles::Focus's near and ahead; urgent and
// pictures are left as they are): the selected row's entry, then its neighbours by distance, then the pages beyond in
// direction (-1 up, 1 down, 0 for both ways). wantedPictures receives the titles whose pictures the rows within
// PICTURE_ROWS show, the nearest first.
void FindFocus(const std::vector<TitleNode> &nodes, size_t selected, int direction, titles::Focus *focus, std::vector<int> *wantedPictures);

}  // namespace dash::screen
