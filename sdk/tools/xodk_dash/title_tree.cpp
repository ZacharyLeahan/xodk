// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The TITLES tab's rows from the title list and the open folders, and what to read first for them (title_tree.hpp).

#include "title_tree.hpp"

#include <algorithm>
#include "dash_settings.hpp"

namespace dash::screen {

namespace {

constexpr const char *LOADING_LABEL = "LOADING...";

// The title folders' paths, as titles::CheckDelete takes them.
std::vector<std::string> ListTitleFolders(const titles::TitleList &list)
{
    std::vector<std::string> folders;
    for (const titles::ListedFolder &folder : list.listedFolders) {
        if (!folder.gone && settings::IsSameFolder(folder.path, folder.location))
            folders.push_back(folder.path);
    }
    return folders;
}

// A node of kind at depth with what every kind has.
TitleNode MakeNode(TitleNodeKind kind, int depth, std::string key, std::string label, bool deploy, std::string path, const std::string &location)
{
    TitleNode node{};
    node.kind = kind;
    node.depth = depth;
    node.key = std::move(key);
    node.label = std::move(label);
    node.deploy = deploy;
    node.path = std::move(path);
    node.location = location;
    return node;
}

// The row of the entry at ref, at depth: a folder not read yet as a plain folder, a title's folder, a plain folder, or
// an XBE of the listed folder's own.
TitleNode MakeEntryNode(const titles::TitleList &list, const std::vector<std::string> &titleFolders, const OpenFolders &open, titles::EntryRef ref,
                        int depth)
{
    const titles::ListedFolder &folder = list.listedFolders[static_cast<size_t>(ref.folder)];
    const titles::ListedEntry &entry = folder.entries[static_cast<size_t>(ref.entry)];
    std::string path = titles::JoinPath(folder.path, entry.name);
    std::string key = TitleNodeKey(folder.location, path);
    TitleNode node = MakeNode(TitleNodeKind::SUBFOLDER, depth, std::move(key), entry.name, folder.deployFolder, std::move(path), folder.location);
    node.entry = ref;
    node.version = entry.version;
    node.unread = entry.state != titles::ReadState::READ;
    bool read = !node.unread && entry.titleCount > 0;
    if (!entry.isDirectory) {
        node.kind = TitleNodeKind::XBE;
        if (read) {
            node.title = entry.firstTitle;
            node.picture = entry.firstTitle;
            node.deletable = titles::CheckDelete(list.titles[static_cast<size_t>(entry.firstTitle)], titleFolders) == titles::DeleteAnswer::FOLDER;
        }
        return node;
    }
    node.open = open.contains(node.key);
    if (!read)
        return node;
    size_t first = static_cast<size_t>(entry.firstTitle);
    node.kind = TitleNodeKind::FOLDER;
    node.title = entry.firstTitle;
    node.count = entry.titleCount;
    node.deletable = titles::CheckDelete(list.titles[first], titleFolders) == titles::DeleteAnswer::FOLDER;
    node.picture = titles::FindFolderXbe(list, first, first + static_cast<size_t>(entry.titleCount));
    return node;
}

// The row under an open folder whose contents are not read yet.
TitleNode MakeLoadingNode(const TitleNode &above)
{
    return MakeNode(TitleNodeKind::LOADING, above.depth + 1, above.key + "?", LOADING_LABEL, above.deploy, above.path, above.location);
}

// Adds the rows of the listed folder at folderIndex at depth: its entries in the list's order, each open folder
// followed by what is in it.
void AddFolderNodes(const titles::TitleList &list, const std::vector<std::string> &titleFolders, const OpenFolders &open, int folderIndex, int depth,
                    std::vector<TitleNode> &nodes)
{
    const titles::ListedFolder &folder = list.listedFolders[static_cast<size_t>(folderIndex)];
    for (size_t index = 0; index < folder.entries.size(); index++) {
        const titles::ListedEntry &entry = folder.entries[index];
        nodes.push_back(MakeEntryNode(list, titleFolders, open, titles::EntryRef{folderIndex, static_cast<int>(index)}, depth));
        // A copy: the vector grows under the node.
        const TitleNode node = nodes.back();
        if (!node.open)
            continue;
        if (node.unread) {
            nodes.push_back(MakeLoadingNode(node));
        } else if (node.kind == TitleNodeKind::FOLDER) {
            for (int xbe = entry.firstTitle; xbe < entry.firstTitle + entry.titleCount; xbe++) {
                const titles::InstalledTitle &title = list.titles[static_cast<size_t>(xbe)];
                TitleNode child = MakeNode(TitleNodeKind::XBE, depth + 1, TitleNodeKey(folder.location, title.path), title.file, folder.deployFolder,
                                           title.path, folder.location);
                child.title = xbe;
                child.deletable = node.deletable;
                child.picture = xbe;
                nodes.push_back(std::move(child));
            }
        } else {
            int inside = titles::FindListedFolder(list, folder.location, node.path);
            bool listed = inside >= 0 && (list.listedFolders[static_cast<size_t>(inside)].state == titles::ReadState::READ
                                          || !list.listedFolders[static_cast<size_t>(inside)].entries.empty());
            if (listed)
                AddFolderNodes(list, titleFolders, open, inside, depth + 1, nodes);
            else
                nodes.push_back(MakeLoadingNode(node));
        }
    }
}

// A title folder's count of the titles read so far, whether it still loads, and whether it holds folders.
void CountTitleFolder(const titles::ListedFolder &folder, TitleNode *node)
{
    node->count = 0;
    node->hasFolders = false;
    for (const titles::ListedEntry &entry : folder.entries) {
        node->count += !entry.isDirectory || (entry.state == titles::ReadState::READ && entry.titleCount > 0);
        node->hasFolders = node->hasFolders || entry.isDirectory;
    }
    node->loading = folder.state != titles::ReadState::READ || folder.unread != 0;
    node->unavailable = folder.state == titles::ReadState::READ && !folder.available;
}

}  // namespace

std::string TitleNodeKey(const std::string &location, const std::string &path)
{
    std::string key = location;
    if (!path.empty()) {
        size_t start = path.size() > location.size() && path[location.size()] == '\\' ? location.size() + 1 : location.size();
        key += ">" + path.substr(std::min(start, path.size()));
    }
    for (char &character : key) {
        if (character >= 'A' && character <= 'Z')
            character = static_cast<char>(character - 'A' + 'a');
    }
    return key;
}

std::vector<TitleNode> ListTitleNodes(const titles::TitleList &list, const OpenFolders &open)
{
    std::vector<TitleNode> nodes;
    std::vector<std::string> titleFolders = ListTitleFolders(list);
    for (size_t index = 0; index < list.listedFolders.size(); index++) {
        const titles::ListedFolder &folder = list.listedFolders[index];
        if (folder.gone || !settings::IsSameFolder(folder.path, folder.location))
            continue;
        std::string key = TitleNodeKey(folder.path);
        TitleNode heading = MakeNode(TitleNodeKind::TITLE_FOLDER, 0, key, titles::FormatTitleFolder(folder.path), folder.deployFolder, folder.path,
                                     folder.path);
        heading.entry.folder = static_cast<int>(index);
        CountTitleFolder(folder, &heading);
        // A title folder that cannot be listed stays where it is in the list, closed.
        heading.open = !heading.unavailable && open.contains(key);
        nodes.push_back(heading);
        if (!heading.open)
            continue;
        if (folder.state != titles::ReadState::READ && folder.entries.empty())
            nodes.push_back(MakeLoadingNode(heading));
        else
            AddFolderNodes(list, titleFolders, open, static_cast<int>(index), 1, nodes);
    }
    return nodes;
}

void RefreshTitleNode(const titles::TitleList &list, const OpenFolders &open, TitleNode *node)
{
    if (node->entry.folder < 0 || static_cast<size_t>(node->entry.folder) >= list.listedFolders.size())
        return;
    const titles::ListedFolder &folder = list.listedFolders[static_cast<size_t>(node->entry.folder)];
    if (node->kind == TitleNodeKind::TITLE_FOLDER) {
        CountTitleFolder(folder, node);
        return;
    }
    if (node->entry.entry < 0 || static_cast<size_t>(node->entry.entry) >= folder.entries.size())
        return;
    *node = MakeEntryNode(list, ListTitleFolders(list), open, node->entry, node->depth);
}

void FindFocus(const std::vector<TitleNode> &nodes, size_t selected, int direction, titles::Focus *focus, std::vector<int> *wantedPictures)
{
    focus->near.clear();
    focus->ahead.clear();
    wantedPictures->clear();
    if (nodes.empty())
        return;
    int count = static_cast<int>(nodes.size());
    int centre = static_cast<int>(std::min(selected, nodes.size() - 1));
    // The rows by their distance from the selected one: it, the one below, the one above, two below, and so on.
    auto visit = [&nodes, count, centre](int distance, int side, auto &&take) {
        int index = centre + distance * side;
        if (index >= 0 && index < count)
            take(nodes[static_cast<size_t>(index)]);
    };
    for (int distance = 0; distance <= PICTURE_ROWS; distance++) {
        for (int side : {1, -1}) {
            if (distance == 0 && side == -1)
                continue;
            visit(distance, side, [focus, wantedPictures, distance](const TitleNode &node) {
                if (distance <= FOCUS_PAGE_ROWS && node.entry.entry >= 0)
                    focus->near.push_back(node.entry);
                if (node.picture >= 0)
                    wantedPictures->push_back(node.picture);
            });
        }
    }
    for (int distance = FOCUS_PAGE_ROWS + 1; distance <= FOCUS_PAGE_ROWS * (1 + FOCUS_PAGES_AHEAD); distance++) {
        for (int side : {1, -1}) {
            if (direction != 0 && side != direction)
                continue;
            visit(distance, side, [focus](const TitleNode &node) {
                if (node.entry.entry >= 0)
                    focus->ahead.push_back(node.entry);
            });
        }
    }
}

}  // namespace dash::screen
