// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title list's rules (titles.hpp): the jobs that read the disk and what their results make of the list, the list's
// order, what is read first, paths, the pictures kept, and what the dash may delete. The disk is read through a Disk
// and nothing else, and no thread is started here, so it is all tested on the PC (tests/xodk_dash_host).

#include "titles.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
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

// Whether two paths or names are the same, letters in either case alike.
bool IsSameName(const std::string &first, const std::string &second)
{
    return strcasecmp(first.c_str(), second.c_str()) == 0;
}

// Whether path is under folder: the next part of it after folder and a backslash goes into next ("E:\\Games\\Kart\\a.xbe"
// under "E:\\Games" gives "Kart"). A drive's top folder is "E:" or "E:\\".
bool IsUnder(const std::string &folder, const std::string &path, std::string *next)
{
    size_t length = folder.size();
    while (length > 0 && folder[length - 1] == '\\')
        length--;
    if (path.size() <= length + 1 || strncasecmp(path.c_str(), folder.c_str(), length) != 0 || path[length] != '\\')
        return false;
    size_t end = path.find('\\', length + 1);
    *next = path.substr(length + 1, end == std::string::npos ? std::string::npos : end - length - 1);
    return !next->empty();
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

// The entries of a listed folder as the tree orders them: the folders A to Z, then the XBEs by file name, letters in
// either case alike; other files are nothing to the list.
std::vector<ListedEntry> OrderEntries(const std::vector<FolderEntry> &entries)
{
    std::vector<ListedEntry> ordered;
    for (const FolderEntry &entry : entries) {
        if (!entry.isDirectory && !IsXbe(entry.name))
            continue;
        ListedEntry listed;
        listed.name = entry.name;
        listed.isDirectory = entry.isDirectory;
        listed.size = entry.isDirectory ? 0 : entry.size;
        listed.written = entry.written;
        ordered.push_back(std::move(listed));
    }
    std::sort(ordered.begin(), ordered.end(), [](const ListedEntry &left, const ListedEntry &right) {
        if (left.isDirectory != right.isDirectory)
            return left.isDirectory;
        return strcasecmp(left.name.c_str(), right.name.c_str()) < 0;
    });
    return ordered;
}

// Takes an entry's titles out of the list: they stay in their places and count for nothing.
void DropTitles(TitleList *list, const ListedEntry &entry)
{
    for (int index = entry.firstTitle; index >= 0 && index < entry.firstTitle + entry.titleCount; index++)
        list->titles[static_cast<size_t>(index)].listed = false;
}

// Takes the listed folder at path under location, and every listed folder under it there, out of the list.
void DropFolders(TitleList *list, const std::string &location, const std::string &path)
{
    std::string next;
    for (ListedFolder &folder : list->listedFolders) {
        if (folder.gone || !IsSameName(folder.location, location) || (!IsSameName(folder.path, path) && !IsUnder(path, folder.path, &next)))
            continue;
        for (const ListedEntry &entry : folder.entries)
            DropTitles(list, entry);
        folder.entries.clear();
        folder.unread = 0;
        folder.gone = true;
    }
}

// The job that reads the details of entry in folder; the entry is queued.
Job MakeDetailsJob(const TitleList &list, const ListedFolder &folder, ListedEntry *entry)
{
    entry->state = ReadState::QUEUED;
    Job job;
    job.kind = JobKind::DETAILS;
    job.epoch = list.epoch;
    job.folder = folder.path;
    job.location = folder.location;
    job.deployFolder = folder.deployFolder;
    job.entry = FolderEntry{entry->name, entry->isDirectory, entry->size, entry->written};
    job.entryChanges = entry->changes;
    return job;
}

// The entry ref names when it is one whose details are unread, else null.
ListedEntry *FindUnread(TitleList *list, EntryRef ref)
{
    if (ref.folder < 0 || static_cast<size_t>(ref.folder) >= list->listedFolders.size())
        return nullptr;
    ListedFolder &folder = list->listedFolders[static_cast<size_t>(ref.folder)];
    if (folder.gone || ref.entry < 0 || static_cast<size_t>(ref.entry) >= folder.entries.size())
        return nullptr;
    ListedEntry &entry = folder.entries[static_cast<size_t>(ref.entry)];
    return entry.state == ReadState::UNREAD ? &entry : nullptr;
}

// Puts a folder's names into the list: the entries that are still there keep what was read of them.
void ApplyNames(TitleList *list, ListedFolder *folder, JobResult &&result)
{
    std::vector<ListedEntry> entries = OrderEntries(result.entries);
    std::vector<ListedEntry> before = std::move(folder->entries);
    std::vector<bool> kept(before.size(), false);
    size_t unread = 0;
    for (ListedEntry &entry : entries) {
        for (size_t index = 0; index < before.size(); index++) {
            ListedEntry &old = before[index];
            // A folder keeps what was read of it (what changes in it is told by path: MarkChanged); an XBE only while its
            // size and date stay.
            bool same = !kept[index] && old.isDirectory == entry.isDirectory && IsSameName(old.name, entry.name)
                        && (entry.isDirectory || (old.size == entry.size && old.written == entry.written));
            if (!same)
                continue;
            kept[index] = true;
            entry.state = old.state;
            entry.firstTitle = old.firstTitle;
            entry.titleCount = old.titleCount;
            entry.changes = old.changes;
            entry.version = old.version;
            break;
        }
        unread += entry.state != ReadState::READ;
    }
    for (size_t index = 0; index < before.size(); index++) {
        if (kept[index])
            continue;
        DropTitles(list, before[index]);
        if (before[index].isDirectory)
            DropFolders(list, folder->location, JoinPath(folder->path, before[index].name));
    }
    folder->entries = std::move(entries);
    folder->unread = unread;
    folder->available = result.available;
    folder->state = ReadState::READ;
    list->structureRevision++;
}

}  // namespace

// --- Jobs

JobResult RunJob(const Disk &disk, const Job &job, const std::atomic<bool> *cancelled)
{
    JobResult result;
    result.job = job;
    switch (job.kind) {
    case JobKind::NAMES:
        result.available = disk.listFolder(job.folder, &result.entries);
        break;
    case JobKind::DETAILS: {
        // An XBE of the folder's own is a title without a folder: the folder is not the title's to measure or delete.
        if (!job.entry.isDirectory) {
            result.titles.push_back(MakeTitle(disk, job.entry, job.folder, "", job.folder, job.location, job.deployFolder));
            break;
        }
        std::string folderPath = JoinPath(job.folder, job.entry.name);
        std::vector<FolderEntry> files;
        if (!disk.listFolder(folderPath, &files))
            break;
        std::sort(files.begin(), files.end(), [](const FolderEntry &left, const FolderEntry &right) {
            return strcasecmp(left.name.c_str(), right.name.c_str()) < 0;
        });
        for (const FolderEntry &file : files) {
            if (!file.isDirectory && IsXbe(file.name))
                result.titles.push_back(MakeTitle(disk, file, folderPath, job.entry.name, job.folder, job.location, job.deployFolder));
        }
        // A deploy folder's titles show their folder's size: the folder is walked once, however many XBEs it holds (a
        // port's folder of thousands of files with many test XBEs was walked once for each).
        if (!result.titles.empty() && job.deployFolder && (cancelled == nullptr || !cancelled->load())) {
            uint64_t bytes = disk.measureFolder(folderPath);
            for (InstalledTitle &title : result.titles)
                title.bytes = bytes;
        }
        break;
    }
    case JobKind::PICTURE:
        result.hasPicture = disk.readPicture && disk.readPicture(job.xbe, &result.picture);
        if (result.hasPicture)
            ScaleDownPicture(&result.picture, job.pictureSide);
        break;
    }
    return result;
}

// --- The list

void BeginList(TitleList *list, const std::vector<TitleFolder> &titleFolders, uint32_t pictureSide)
{
    list->titles.clear();
    list->listedFolders.clear();
    list->pictureSide = pictureSide;
    list->epoch++;
    list->structureRevision++;
    for (const TitleFolder &titleFolder : titleFolders) {
        ListedFolder folder;
        folder.path = titleFolder.path;
        folder.location = titleFolder.path;
        folder.deployFolder = titleFolder.deployFolder;
        list->listedFolders.push_back(std::move(folder));
    }
}

int FindListedFolder(const TitleList &list, const std::string &location, const std::string &path)
{
    for (size_t index = 0; index < list.listedFolders.size(); index++) {
        const ListedFolder &folder = list.listedFolders[index];
        if (!folder.gone && IsSameName(folder.path, path) && IsSameName(folder.location, location))
            return static_cast<int>(index);
    }
    return -1;
}

int AddListedFolder(TitleList *list, const std::string &path, const std::string &location, bool deployFolder)
{
    int found = FindListedFolder(*list, location, path);
    if (found >= 0)
        return found;
    ListedFolder folder;
    folder.path = path;
    folder.location = location;
    folder.deployFolder = deployFolder;
    list->listedFolders.push_back(std::move(folder));
    list->structureRevision++;
    return static_cast<int>(list->listedFolders.size() - 1);
}

std::optional<Job> ChooseJob(TitleList *list, const Focus &focus)
{
    // Names first: a folder's rows before any row's details.
    for (ListedFolder &folder : list->listedFolders) {
        if (folder.gone || folder.state != ReadState::UNREAD)
            continue;
        folder.state = ReadState::QUEUED;
        Job job;
        job.kind = JobKind::NAMES;
        job.epoch = list->epoch;
        job.folder = folder.path;
        job.location = folder.location;
        job.deployFolder = folder.deployFolder;
        return job;
    }
    if (ListedEntry *entry = FindUnread(list, focus.urgent))
        return MakeDetailsJob(*list, list->listedFolders[static_cast<size_t>(focus.urgent.folder)], entry);
    for (EntryRef ref : focus.near) {
        if (ListedEntry *entry = FindUnread(list, ref))
            return MakeDetailsJob(*list, list->listedFolders[static_cast<size_t>(ref.folder)], entry);
    }
    for (int index : focus.pictures) {
        if (index < 0 || static_cast<size_t>(index) >= list->titles.size())
            continue;
        InstalledTitle &title = list->titles[static_cast<size_t>(index)];
        if (!title.listed || title.pictureQueued || title.pictureState == PictureState::NONE)
            continue;
        title.pictureQueued = true;
        Job job;
        job.kind = JobKind::PICTURE;
        job.epoch = list->epoch;
        job.title = index;
        job.xbe = title.path;
        job.pictureSide = list->pictureSide;
        return job;
    }
    for (EntryRef ref : focus.ahead) {
        if (ListedEntry *entry = FindUnread(list, ref))
            return MakeDetailsJob(*list, list->listedFolders[static_cast<size_t>(ref.folder)], entry);
    }
    // The rest, folder by folder from the top. A folder's unread count says at once when it has none.
    for (ListedFolder &folder : list->listedFolders) {
        if (folder.gone || folder.unread == 0)
            continue;
        for (ListedEntry &entry : folder.entries) {
            if (entry.state == ReadState::UNREAD)
                return MakeDetailsJob(*list, folder, &entry);
        }
    }
    return std::nullopt;
}

ResultOutcome ApplyResult(TitleList *list, JobResult &&result, TitlePicture *picture)
{
    ResultOutcome outcome;
    const Job &job = result.job;
    if (job.epoch != list->epoch)
        return outcome;
    if (job.kind == JobKind::PICTURE) {
        if (job.title < 0 || static_cast<size_t>(job.title) >= list->titles.size())
            return outcome;
        InstalledTitle &title = list->titles[static_cast<size_t>(job.title)];
        title.pictureQueued = false;
        if (!title.listed || title.path != job.xbe)
            return outcome;
        title.pictureState = result.hasPicture ? PictureState::AVAILABLE : PictureState::NONE;
        outcome.kind = ResultKind::PICTURE;
        outcome.title = job.title;
        outcome.hasPicture = result.hasPicture;
        if (result.hasPicture)
            *picture = std::move(result.picture);
        return outcome;
    }
    int folderIndex = FindListedFolder(*list, job.location, job.folder);
    if (folderIndex < 0)
        return outcome;
    ListedFolder &folder = list->listedFolders[static_cast<size_t>(folderIndex)];
    if (job.kind == JobKind::NAMES) {
        // Names asked for again while this listing ran (MarkChanged) are listed once more: the folder stays unread.
        bool asked = folder.state == ReadState::QUEUED;
        ApplyNames(list, &folder, std::move(result));
        if (!asked)
            folder.state = ReadState::UNREAD;
        outcome.kind = ResultKind::NAMES;
        outcome.folder = folderIndex;
        return outcome;
    }
    for (size_t index = 0; index < folder.entries.size(); index++) {
        ListedEntry &entry = folder.entries[index];
        if (entry.isDirectory != job.entry.isDirectory || !IsSameName(entry.name, job.entry.name))
            continue;
        // The entry changed on the disk while the job ran: it is unread again, and read again.
        if (entry.changes != job.entryChanges || entry.state != ReadState::QUEUED)
            return outcome;
        DropTitles(list, entry);
        entry.firstTitle = result.titles.empty() ? -1 : static_cast<int>(list->titles.size());
        entry.titleCount = static_cast<int>(result.titles.size());
        for (InstalledTitle &title : result.titles)
            list->titles.push_back(std::move(title));
        entry.state = ReadState::READ;
        entry.version++;
        folder.unread--;
        list->detailRevision++;
        outcome.kind = ResultKind::DETAILS;
        outcome.entry = EntryRef{folderIndex, static_cast<int>(index)};
        return outcome;
    }
    return outcome;
}

bool MarkChanged(TitleList *list, const std::string &path)
{
    bool shown = false;
    std::string next;
    for (ListedFolder &folder : list->listedFolders) {
        if (folder.gone)
            continue;
        // The folder itself was made, deleted or renamed: what it holds is listed again.
        if (IsSameName(folder.path, path)) {
            folder.state = ReadState::UNREAD;
            shown = true;
            continue;
        }
        if (!IsUnder(folder.path, path, &next))
            continue;
        shown = true;
        folder.state = ReadState::UNREAD;
        for (ListedEntry &entry : folder.entries) {
            if (!IsSameName(entry.name, next))
                continue;
            entry.changes++;
            if (entry.state == ReadState::READ)
                folder.unread++;
            entry.state = ReadState::UNREAD;
        }
    }
    return shown;
}

std::string FindShownPath(const TitleList &list, const std::string &path)
{
    std::string shown;
    size_t deepest = 0;
    std::string next;
    for (const ListedFolder &folder : list.listedFolders) {
        if (folder.gone)
            continue;
        if (IsSameName(folder.path, path))
            return path;
        if (IsUnder(folder.path, path, &next) && folder.path.size() >= deepest) {
            deepest = folder.path.size();
            shown = JoinPath(folder.path, next);
        }
    }
    return shown;
}

bool IsComplete(const TitleList &list)
{
    for (const ListedFolder &folder : list.listedFolders) {
        if (!folder.gone && (folder.state != ReadState::READ || folder.unread != 0))
            return false;
    }
    return true;
}

Progress GetProgress(const TitleList &list)
{
    Progress progress;
    for (const ListedFolder &folder : list.listedFolders) {
        if (folder.gone)
            continue;
        progress.entries += folder.entries.size();
        progress.read += folder.entries.size() - folder.unread;
    }
    return progress;
}

namespace {

// Adds the titles read so far in folder, and in the listed plain folders under it, to reply, in the tree's order.
void AddTitleLines(const TitleList &list, const ListedFolder &folder, std::string &reply)
{
    for (const ListedEntry &entry : folder.entries) {
        for (int index = entry.firstTitle; index >= 0 && index < entry.firstTitle + entry.titleCount; index++) {
            const InstalledTitle &title = list.titles[static_cast<size_t>(index)];
            reply += " title\t";
            reply += title.location;
            reply += '\t';
            reply += title.path;
            reply += '\t';
            for (char character : title.name)
                reply += character == '\t' || character == '\r' || character == '\n' ? ' ' : character;
            reply += "\r\n";
        }
        if (!entry.isDirectory || entry.state != ReadState::READ || entry.titleCount != 0)
            continue;
        int inside = FindListedFolder(list, folder.location, JoinPath(folder.path, entry.name));
        if (inside >= 0)
            AddTitleLines(list, list.listedFolders[static_cast<size_t>(inside)], reply);
    }
}

}  // namespace

std::string FormatTitlesReply(const TitleList &list)
{
    Progress progress = GetProgress(list);
    std::string reply = "200-Titles\r\n scan\t";
    reply += IsComplete(list) ? "complete" : "loading";
    reply += '\t' + std::to_string(progress.read) + '\t' + std::to_string(progress.entries) + "\r\n";
    for (const ListedFolder &folder : list.listedFolders) {
        if (folder.gone || !IsSameName(folder.path, folder.location))
            continue;
        reply += " folder\t" + folder.path + '\t' + (folder.deployFolder ? "deploy" : "other") + '\t' + (folder.available ? "available" : "unavailable")
                 + "\r\n";
    }
    for (const ListedFolder &folder : list.listedFolders) {
        if (!folder.gone && IsSameName(folder.path, folder.location))
            AddTitleLines(list, folder, reply);
    }
    reply += "200 End\r\n";
    return reply;
}

void ListFolder(const Disk &disk, const std::string &folder, const std::string &location, bool deployFolder, TitleList *list)
{
    int index = AddListedFolder(list, folder, location, deployFolder);
    // The folder's names again, as a folder read twice is read twice; then everything the list has unread.
    if (list->listedFolders[static_cast<size_t>(index)].state == ReadState::READ)
        list->listedFolders[static_cast<size_t>(index)].state = ReadState::UNREAD;
    TitlePicture picture;
    while (std::optional<Job> job = ChooseJob(list, Focus{}))
        ApplyResult(list, RunJob(disk, *job), &picture);
}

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

void ScaleDownPicture(TitlePicture *picture, uint32_t side)
{
    uint32_t width = picture->width;
    uint32_t height = picture->height;
    bool powersOfTwo = std::has_single_bit(width) && std::has_single_bit(height) && std::has_single_bit(side);
    if (!powersOfTwo || (width <= side && height <= side) || picture->pixels.size() != static_cast<size_t>(width) * height)
        return;
    // A channel's light for each of its 256 values (gamma 2.2), made at the first picture: the only powers taken. A
    // texel's average light goes back to a value by a search in the same table (eight comparisons), so a picture costs
    // sums and comparisons alone, and a square of one colour comes back as that colour exactly.
    static float light[256];
    if (light[255] == 0) {
        for (int value = 0; value < 256; value++)
            light[value] = std::pow(static_cast<float>(value) / 255.0f, 2.2f);
    }
    auto encode = [](float average) {
        const float *above = std::lower_bound(std::begin(light), std::end(light), average);
        if (above == std::end(light))
            return uint32_t{255};
        if (above == std::begin(light))
            return uint32_t{0};
        return static_cast<uint32_t>(*above - average <= average - *(above - 1) ? above - light : above - 1 - light);
    };
    uint32_t stepX = width > side ? width / side : 1;
    uint32_t stepY = height > side ? height / side : 1;
    uint32_t scaledWidth = width / stepX;
    uint32_t scaledHeight = height / stepY;
    float texels = static_cast<float>(stepX * stepY);
    std::vector<uint32_t> scaled(static_cast<size_t>(scaledWidth) * scaledHeight);
    for (uint32_t y = 0; y < scaledHeight; y++) {
        for (uint32_t x = 0; x < scaledWidth; x++) {
            float sums[3] = {0, 0, 0};
            uint32_t alpha = 0;
            for (uint32_t sourceY = y * stepY; sourceY < (y + 1) * stepY; sourceY++) {
                for (uint32_t sourceX = x * stepX; sourceX < (x + 1) * stepX; sourceX++) {
                    uint32_t pixel = picture->pixels[static_cast<size_t>(sourceY) * width + sourceX];
                    for (int channel = 0; channel < 3; channel++)
                        sums[channel] += light[(pixel >> (8 * channel)) & 0xFF];
                    alpha += pixel >> 24;
                }
            }
            uint32_t pixel = static_cast<uint32_t>(static_cast<float>(alpha) / texels + 0.5f) << 24;
            for (int channel = 0; channel < 3; channel++)
                pixel |= encode(sums[channel] / texels) << (8 * channel);
            scaled[static_cast<size_t>(y) * scaledWidth + x] = pixel;
        }
    }
    picture->width = scaledWidth;
    picture->height = scaledHeight;
    picture->pixels = std::move(scaled);
}

int FindFolderXbe(const TitleList &list, size_t first, size_t end)
{
    for (size_t index = first; index < end && index < list.titles.size(); index++) {
        if (strcasecmp(list.titles[index].file.c_str(), "default.xbe") == 0)
            return static_cast<int>(index);
    }
    return end == first + 1 && first < list.titles.size() ? static_cast<int>(first) : -1;
}

bool IsListed(const TitleList &list, const std::string &location, const std::string &folder)
{
    int index = FindListedFolder(list, location, folder);
    return index >= 0 && list.listedFolders[static_cast<size_t>(index)].state == ReadState::READ;
}

bool IsAvailable(const TitleList &list, const std::string &location)
{
    int index = FindListedFolder(list, location, location);
    return index < 0 || list.listedFolders[static_cast<size_t>(index)].available;
}

std::string_view FindTitleName(const TitleList &list, uint32_t titleId)
{
    if (titleId == 0)
        return {};
    for (const InstalledTitle &title : list.titles) {
        if (title.listed && title.titleId == titleId && !title.certificateName.empty())
            return title.certificateName;
    }
    return {};
}

std::string_view FindTitlePath(const TitleList &list, uint32_t titleId)
{
    const auto title = std::ranges::find_if(list.titles, [titleId](const InstalledTitle &candidate) {
        return candidate.listed && candidate.titleId == titleId && titleId != 0;
    });
    return title == list.titles.end() ? std::string_view() : std::string_view(title->path);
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

// --- The pictures the screen holds

PictureSlots::PictureSlots()
{
    ClearPictureSlots(this);
}

void ClearPictureSlots(PictureSlots *slots)
{
    for (int &title : slots->titles)
        title = -1;
    slots->used = 0;
}

int FindPictureSlot(const PictureSlots &slots, int title)
{
    for (size_t index = 0; title >= 0 && index < MAX_TITLE_PICTURES; index++) {
        if (slots.titles[index] == title)
            return static_cast<int>(index);
    }
    return -1;
}

void PlanPictureSlots(PictureSlots *slots, const std::vector<int> &wanted, std::vector<int> *released, std::vector<int> *missing)
{
    released->clear();
    missing->clear();
    size_t count = std::min(wanted.size(), MAX_TITLE_PICTURES);
    for (size_t index = 0; index < MAX_TITLE_PICTURES; index++) {
        int title = slots->titles[index];
        if (title < 0 || std::find(wanted.begin(), wanted.begin() + static_cast<ptrdiff_t>(count), title) != wanted.begin() + static_cast<ptrdiff_t>(count))
            continue;
        slots->titles[index] = -1;
        slots->used--;
        released->push_back(static_cast<int>(index));
    }
    for (size_t index = 0; index < count; index++) {
        bool again = std::find(wanted.begin(), wanted.begin() + static_cast<ptrdiff_t>(index), wanted[index]) != wanted.begin() + static_cast<ptrdiff_t>(index);
        if (!again && FindPictureSlot(*slots, wanted[index]) < 0)
            missing->push_back(wanted[index]);
    }
}

int TakePictureSlot(PictureSlots *slots, int title)
{
    for (size_t index = 0; index < MAX_TITLE_PICTURES; index++) {
        if (slots->titles[index] >= 0)
            continue;
        slots->titles[index] = title;
        slots->used++;
        return static_cast<int>(index);
    }
    return -1;
}

}  // namespace dash::titles
