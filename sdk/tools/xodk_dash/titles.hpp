// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The titles the dash starts: those in the title folders (dash_settings.hpp). A title is a folder with its XBEs and
// data, or an XBE that lies directly in a title folder (a drive's top folder holds the dashboard's), which has no folder
// of its own. A folder with no XBE of its own (a drive's top folder holds many) is a plain folder: what is in it is read
// only when it is opened, one level at a time, so a title folder as big as a whole drive is never searched whole.
//
// The list is read in steps, so a folder of hundreds of titles never holds the screen up. A folder's names come first
// (one listing): its folders A to Z, letters in either case alike, then its XBEs by file name, each a row at once. A
// folder's place never depends on what is in it, so no row moves as the rest arrives. Each entry's details (whether a
// folder is a title, its XBEs' names and IDs, its size and date) and each title's picture are read by jobs: the main
// thread chooses them (ChooseJob: what the screen shows first, then what it is about to show, then the rest), a worker
// thread carries them out on the disk (RunJob, titles.cpp's worker), and the main thread puts the results into the
// list (ApplyResult). The list itself belongs to the main thread alone; a job and its result are values.
//
// Only a title's own folder is ever deleted, and only under the deploy folder (CheckDelete): never an XBE by itself, a
// title folder, a drive's top folder or anything in another title folder.

#pragma once

#include <atomic>
#include <cstdint>
#include <ctime>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dash::titles {

// What the list knows of a title's picture (its XBE's title image).
enum class PictureState : uint8_t {
    UNKNOWN,    // the XBE was not read for it yet
    NONE,       // the XBE carries none the dash can show
    AVAILABLE,  // it carries one: read again whenever the screen wants its texture
};

struct InstalledTitle {
    std::string name;      // the name in the XBE's certificate, else the folder's name (the file's without a folder)
    std::string certificateName;  // the name in the XBE's certificate, empty when it names none
    uint32_t titleId;      // the title ID in the XBE's certificate, which an Xbox Live service names the title by; 0 when
                           // the file could not be read as an XBE
    std::string folder;    // the title's folder's own name, "demo"; empty when it has no folder of its own
    std::string file;      // the XBE's file name, "default.xbe"
    std::string path;      // the XBE, "E:\XODK-DEV\demo\default.xbe"
    std::string location;  // the title folder it is in, "E:\XODK-DEV"
    std::string parent;    // the folder its folder is in (or the XBE itself, without one): location, or a folder under it
    bool inDeployFolder;   // location is the deploy folder
    bool ownsFolder;       // the XBE is in a folder of the title's own; false directly in a title folder or a plain folder
    uint64_t bytes;        // everything in the title's folder (measured in the deploy folder only, else 0); without a
                           // folder of its own, the XBE's size
    time_t deployed;       // when the XBE was last written (UTC)
    bool listed = true;    // false once its entry left the list or was read again: the title stays where it is in
                           // TitleList::titles, so that indexes hold, and counts for nothing
    PictureState pictureState = PictureState::UNKNOWN;
    bool pictureQueued = false;  // a job reads its picture now
};

// The most pictures the screen holds textures of: those of the rows around the selected one. A picture is scaled down
// to the size its row draws it at before it becomes a texture: 4 KB of GPU memory at 32 x 32 texels (the rows at
// 720p), 1 KB at 16 x 16 (480p), so the textures take 256 KB at the most, however many titles the list has.
inline constexpr size_t MAX_TITLE_PICTURES = 64;

// The side the rows' pictures are scaled down to when the screen names none: the rows' at 720p.
inline constexpr uint32_t DEFAULT_PICTURE_SIDE = 32;

// A title's picture: A8R8G8B8 pixels, row after row. A disk reads it as the XBE holds it (128 x 128); a job hands it on
// scaled down (ScaleDownPicture), and the screen makes a texture of it.
struct TitlePicture {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint32_t> pixels;
};

// How far something on the disk is read.
enum class ReadState : uint8_t {
    UNREAD,
    QUEUED,  // a job reads it now
    READ,
};

// One entry of a listed folder that the tree shows: a folder in it, or an XBE directly in it.
struct ListedEntry {
    std::string name;       // its own name, "Kart" or "loose.xbe"
    bool isDirectory = false;
    uint64_t size = 0;      // an XBE's, in bytes
    time_t written = 0;     // when it was last written (UTC)
    ReadState state = ReadState::UNREAD;  // its details: a folder's XBEs, an XBE's certificate
    int firstTitle = -1;    // once read, its XBEs in TitleList::titles: a folder's, by file name; an XBE's own one
    int titleCount = 0;     // 0 for a folder without an XBE of its own: a plain folder
    uint32_t changes = 0;   // counts what changed it on the disk since the list began: a job from before is dropped
    uint32_t version = 0;   // counts the changes to the entry in the list, for a screen that keeps its row
};

// A folder whose names the tree shows: a title folder, or a plain folder under one that was opened. A folder can be
// under two title folders (E: and E:\Games), each read as it is opened there.
struct ListedFolder {
    std::string path;
    std::string location;      // the title folder it is under (its own path for a title folder)
    bool deployFolder = false; // location is the deploy folder
    ReadState state = ReadState::UNREAD;  // its names
    bool available = true;     // false once it was listed and its drive or the folder is not there, or it cannot be read
    bool gone = false;         // the folder left the list (its entry in the folder above went): kept, so that indexes hold
    std::vector<ListedEntry> entries;  // its folders A to Z without regard to case, then its XBEs by file name
    size_t unread = 0;         // how many entries' details are not read yet
};

// An entry of the list, by its folder's index in TitleList::listedFolders and its own in that folder's entries. It
// holds until the list's structure changes (TitleList::structureRevision).
struct EntryRef {
    int folder = -1;
    int entry = -1;
};

// What the title folders hold, as far as it was read. The main thread's.
struct TitleList {
    std::vector<InstalledTitle> titles;       // in the order they were read; never moved or removed (InstalledTitle::listed)
    std::vector<ListedFolder> listedFolders;  // the title folders in the settings' order, then the plain folders opened
    uint32_t pictureSide = DEFAULT_PICTURE_SIDE;  // the side a picture is scaled down to as it is read: a power of two,
                                                  // the size the screen's rows draw it at or the next one above
    uint32_t epoch = 0;              // counts the times the list was begun: a job of an earlier list is dropped
    uint32_t structureRevision = 0;  // counts the changes that add or remove rows: names arrived, an entry went
    uint32_t detailRevision = 0;     // counts the entries' details that arrived
};

// --- The disk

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
    // The title image an XBE carries as pixels, from one more read of the XBE; false when it has none. A disk without
    // the call reads no pictures.
    std::function<bool(const std::string &xbe, TitlePicture *picture)> readPicture;
};

// --- Jobs: what is read from the disk, one piece at a time

enum class JobKind : uint8_t {
    NAMES,    // a folder's names: one listing
    DETAILS,  // one entry's details: a folder's XBEs with their certificates and, in the deploy folder, its size; an
              // XBE's certificate
    PICTURE,  // one title's picture, scaled down
};

// A piece of work on the disk, as a value: it names what to read by path, never by a place in the list.
struct Job {
    JobKind kind = JobKind::NAMES;
    uint32_t epoch = 0;         // the list's when the job was chosen
    std::string folder;         // NAMES: the folder to list; DETAILS: the folder the entry is in
    std::string location;       // the title folder it is under
    bool deployFolder = false;
    FolderEntry entry{};        // DETAILS: the entry, as the listing gave it
    uint32_t entryChanges = 0;  // DETAILS: the entry's ListedEntry::changes when the job was chosen
    int title = -1;             // PICTURE: the title in TitleList::titles
    std::string xbe;            // PICTURE: its XBE
    uint32_t pictureSide = DEFAULT_PICTURE_SIDE;
};

// What a job read.
struct JobResult {
    Job job;
    bool available = false;             // NAMES: the folder could be listed
    std::vector<FolderEntry> entries;   // NAMES: what it holds
    std::vector<InstalledTitle> titles; // DETAILS: the entry's XBEs as titles, by file name
    bool hasPicture = false;            // PICTURE: the XBE carries one
    TitlePicture picture;               // PICTURE: it, scaled down to the job's side
};

// Carries job out on disk: every disk read the list needs is made here and nowhere else, so a thread that runs it holds
// no lock and the main thread never waits for it. When cancelled is set while a folder is measured, the rest of the
// folder is left unmeasured (the result is then dropped by whoever cancelled).
[[nodiscard]] JobResult RunJob(const Disk &disk, const Job &job, const std::atomic<bool> *cancelled = nullptr);

// --- The list's rules, which read no files themselves (title_list.cpp)

// A title folder of the settings, for BeginList.
struct TitleFolder {
    std::string path;
    bool deployFolder = false;
};

// Begins the list anew for titleFolders: each is in it at once, its names unread, and every job chosen before is
// dropped when its result comes (TitleList::epoch).
void BeginList(TitleList *list, const std::vector<TitleFolder> &titleFolders, uint32_t pictureSide);

// The listed folder at path under the title folder location, or -1; letters in either case alike.
[[nodiscard]] int FindListedFolder(const TitleList &list, const std::string &location, const std::string &path);

// Puts the plain folder at path under location into the list, its names unread, for a folder that is opened. Returns
// its index (the one it has when it is listed already).
int AddListedFolder(TitleList *list, const std::string &path, const std::string &location, bool deployFolder);

// What the screen needs read first.
struct Focus {
    std::vector<EntryRef> near;   // the entries of the rows around the selected one, the nearest first
    std::vector<EntryRef> ahead;  // those of the next pages in the direction the selection moves, the nearest first
    std::vector<int> pictures;    // the titles whose pictures the screen wants and does not hold, the nearest first
    EntryRef urgent;              // an entry the user asked to open before it was read: read before the others
};

// The next job, or nothing when all is read or queued: the names of every listed folder first (rows before details),
// then the urgent entry, the entries near the selection, the pictures wanted, the entries ahead, and at last whatever
// is unread, folder by folder from the top. What it chooses is marked queued, so it is chosen once.
[[nodiscard]] std::optional<Job> ChooseJob(TitleList *list, const Focus &focus);

// What a result did to the list.
enum class ResultKind : uint8_t {
    DROPPED,  // it was of an earlier list, or of an entry or a title that went or changed since
    NAMES,    // a folder's names are in the list: rows were added or removed
    DETAILS,  // an entry's details are in the list
    PICTURE,  // a title's picture was read: picture holds it when the XBE carries one
};

struct ResultOutcome {
    ResultKind kind = ResultKind::DROPPED;
    EntryRef entry;       // DETAILS: the entry
    int folder = -1;      // NAMES: the folder
    int title = -1;       // PICTURE: the title
    bool hasPicture = false;
};

// Puts a job's result into the list. Names keep each entry that is still there with what was read of it (an XBE only
// while its size and date are the same) and in the list's order; an entry that went takes its titles and, for a plain
// folder that was opened, what was listed under it out of the list. picture receives a PICTURE result's pixels.
ResultOutcome ApplyResult(TitleList *list, JobResult &&result, TitlePicture *picture);

// Something at path (a file or a folder, by its drive path) was written, made, renamed or deleted: every listed folder
// above it lists its names again, and the entry on the way to it in each is read again. The rows stay as they are
// until the new names and details arrive. False when no listed folder is above path (nothing the list shows).
bool MarkChanged(TitleList *list, const std::string &path);

// What the list shows of path: the entry on the way to it in the deepest listed folder above it ("E:\XODK-DEV\demo" for
// a file in that title's folder), or path itself when it is a listed folder; empty when the list shows nothing of it.
// A title's upload of thousands of files is one such path, which MarkChanged takes when the upload is over.
[[nodiscard]] std::string FindShownPath(const TitleList &list, const std::string &path);

// Whether every listed folder's names and every entry's details are read: the list is all the folders hold.
[[nodiscard]] bool IsComplete(const TitleList &list);

// How many entries' details are read, and how many entries the listed folders have.
struct Progress {
    size_t read = 0;
    size_t entries = 0;
};
[[nodiscard]] Progress GetProgress(const TitleList &list);

// The answer to the FTP server's SITE TITLES: between "200-Titles" and "200 End" a line saying how far the list is
// read (" scan<TAB>loading|complete<TAB>READ<TAB>ENTRIES", which a tool from before it skips as it skips every line it
// does not know), then each title folder (" folder<TAB>PATH<TAB>deploy|other<TAB>available|unavailable") and each
// title read so far (" title<TAB>TITLE FOLDER<TAB>XBE<TAB>NAME"), in the tree's order.
[[nodiscard]] std::string FormatTitlesReply(const TitleList &list);

// Reads folder under location whole through disk into list, job by job on the calling thread: its names, then every
// entry's details. For tests and tools; the dash itself reads through its worker.
void ListFolder(const Disk &disk, const std::string &folder, const std::string &location, bool deployFolder, TitleList *list);

// name in folder: "E:\Games" and "Kart" give "E:\Games\Kart"; a drive's top folder, "E:" or "E:\", gives "E:\Kart".
[[nodiscard]] std::string JoinPath(const std::string &folder, const std::string &name);

// A title folder as the screen names it: a drive's top folder with its backslash ("E:" is "E:\"), any other as it is.
[[nodiscard]] std::string FormatTitleFolder(const std::string &folder);

// The name of the XBE at path when its certificate names none: its folder's, or in a drive's top folder its file's.
[[nodiscard]] std::string GetFallbackName(const std::string &path);

// Scales picture down so that neither side is more than side texels (a power of two): each texel the average of the
// square of texels it covers (a box filter), taken in linear light so that thin bright lettering keeps its weight. A
// picture that is small enough already, or whose sides are not powers of two, stays as it is.
void ScaleDownPicture(TitlePicture *picture, uint32_t side);

// The XBE that stands for a title's folder, among the folder's XBEs list.titles[first] to list.titles[end - 1]: its
// default.xbe, which is what SITE LAUNCH starts for a folder (ftp_server.cpp), else its only XBE. -1 for a folder of
// several XBEs without a default.xbe: none of them is the title more than another.
[[nodiscard]] int FindFolderXbe(const TitleList &list, size_t first, size_t end);

// Whether list read folder's names under the title folder location.
[[nodiscard]] bool IsListed(const TitleList &list, const std::string &location, const std::string &folder);

// Whether the title folder location could be listed when list was read (true while list has not read it).
[[nodiscard]] bool IsAvailable(const TitleList &list, const std::string &location);

// The certificate's name of the first title in list whose title ID is titleId, for naming the title a friend is in
// (live_friends.hpp); empty when list has no such title with a name, and for titleId 0. The list holds what was read
// so far of the folders that are listed: a title not read yet has no name here, and the caller falls back as it does
// for a title that is not on the console. Reads the list alone: never the disk.
[[nodiscard]] std::string_view FindTitleName(const TitleList &list, uint32_t titleId);

// The XBE of the first title in list whose title ID is titleId, to start the title an invitation is to; empty as above.
[[nodiscard]] std::string_view FindTitlePath(const TitleList &list, uint32_t titleId);

// The title's own folder, "E:\XODK-DEV\demo"; empty when it has none.
[[nodiscard]] std::string GetOwnFolder(const InstalledTitle &title);

// Whether the dash may delete a title, which is always its whole folder.
enum class DeleteAnswer : uint8_t {
    FOLDER,                // yes: its own folder, under the deploy folder
    NOT_IN_DEPLOY_FOLDER,  // it is in another title folder: the user's own titles
    NO_OWN_FOLDER,         // an XBE directly in a title folder or a plain folder: its folder is not the title's
    TITLE_FOLDER,          // its folder is itself one of titleFolders
    DRIVE,                 // its folder is a drive's top folder
};

[[nodiscard]] DeleteAnswer CheckDelete(const InstalledTitle &title, const std::vector<std::string> &titleFolders);

// Why not, as the screen says it; empty for FOLDER.
[[nodiscard]] const char *DescribeDeleteAnswer(DeleteAnswer answer);

// --- The pictures the screen holds (title_list.cpp)

// The textures of the titles' pictures, at most MAX_TITLE_PICTURES: which title each slot holds. The screen owns the
// textures themselves (a slot's index is its texture's); these are the rules of which stay.
struct PictureSlots {
    int titles[MAX_TITLE_PICTURES];  // the title a slot holds, -1 for a free one
    size_t used;

    PictureSlots();
};

void ClearPictureSlots(PictureSlots *slots);

// The slot that holds title's picture, or -1.
[[nodiscard]] int FindPictureSlot(const PictureSlots &slots, int title);

// Keeps the slots of the titles in wanted (the titles of the rows around the selected one, the nearest first, at most
// MAX_TITLE_PICTURES counted) and frees the others: released receives the freed slots' indexes, whose textures the
// caller may keep for the pictures that come. missing receives the wanted titles no slot holds, the nearest first:
// the pictures to ask for.
void PlanPictureSlots(PictureSlots *slots, const std::vector<int> &wanted, std::vector<int> *released, std::vector<int> *missing);

// A free slot for title's picture, which now holds it, or -1 when every slot is taken.
[[nodiscard]] int TakePictureSlot(PictureSlots *slots, int title);

// --- The console's titles (titles.cpp)

// The worker thread that carries the jobs out on the console's disk. Every call is the main thread's and returns at
// once, but StopWorker and HoldWorker, which wait for the job that runs (each with a limit).
void StartWorker();

// Stops the worker and waits for it to end: before a title is launched and as the dash ends, after which it is not
// started again. What it had not read is dropped.
void StopWorker();

// Hands a job to the worker.
void SubmitJob(Job &&job);

// How many jobs the worker has that it has not finished: the main thread hands it one or two at a time, so that what
// it reads next follows the screen.
[[nodiscard]] size_t CountWaitingJobs();

// The next finished job's result; false when there is none now.
[[nodiscard]] bool TakeResult(JobResult *result);

// Holds the worker back between jobs while paused: while files move over FTP, the disk is the transfers'.
void PauseWorker(bool paused);

// Holds the worker back as PauseWorker(true) does and waits until it runs no job (for at most milliseconds): before
// the dash deletes a folder, so that no job reads in it. The jobs it has stay its own; PauseWorker(false) lets it go
// on. False when the job that runs did not end in time.
[[nodiscard]] bool HoldWorker(uint32_t milliseconds);

// The answer to SITE TITLES the main thread made last (FormatTitlesReply), for the FTP server's threads: text, so that
// handing it over copies no list.
void PublishReply(std::string &&reply);
[[nodiscard]] std::string GetPublishedReply();

// The name of the XBE at path: its certificate's, else GetFallbackName's.
[[nodiscard]] std::string ReadTitleName(const std::string &path);

}  // namespace dash::titles
