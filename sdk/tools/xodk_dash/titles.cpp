// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title list on the console (titles.hpp): the disk read through XODK's storage, each XBE named from its certificate
// and given its title ID (xodk::title::ReadXbeTitle), the worker thread that carries the list's jobs out, and the
// answer the FTP server gives to SITE TITLES.

#include "titles.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <xodk.hpp>
#include "dash_settings.hpp"

namespace dash::titles {

namespace {

namespace storage = xodk::console::storage;

// Set while the worker is being stopped: the job that runs ends at its next step.
std::atomic<bool> workerStopping{false};

// Everything in folder and its subfolders, in bytes; what was counted so far when the worker is stopped meanwhile.
uint64_t MeasureFolder(const std::string &folder)
{
    uint64_t bytes = 0;
    std::vector<storage::DirectoryEntry> entries;
    if (storage::ListDirectory(folder.c_str(), &entries) != storage::ListResult::SUCCESS)
        return 0;
    for (const storage::DirectoryEntry &entry : entries) {
        if (workerStopping.load())
            break;
        bytes += entry.isDirectory ? MeasureFolder(JoinPath(folder, entry.name)) : entry.size;
    }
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

// The XBE's title image, when it is a DXT1 texture: its section read and decoded to pixels.
bool ReadPicture(const std::string &xbe, TitlePicture *picture)
{
    xodk::graphics::image::Image image;
    if (!xodk::title::ReadXbeImage(xbe.c_str(), xodk::title::TitleImageKind::TITLE, &image))
        return false;
    picture->width = image.width;
    picture->height = image.height;
    picture->pixels = std::move(image.pixels);
    return true;
}

// The console's disk, as the list reads it.
const Disk CONSOLE_DISK{ListConsoleFolder, ReadCertificate, MeasureFolder, ReadPicture};

// --- The worker

// How long the worker waits for a job before it looks again whether it should stop or is held back, and how long a
// stop waits for the job that runs.
constexpr std::chrono::milliseconds WORKER_WAIT{100};
constexpr uint32_t STOP_WAIT_MS = 5000;

// What the main thread and the worker share: the lock is held to move a job or a result in or out, never while the
// disk is read.
struct Worker {
    std::mutex lock;
    std::condition_variable wake;  // a job came, or the worker should stop
    std::condition_variable idle;  // the worker finished a job
    std::deque<Job> jobs;
    std::deque<JobResult> results;
    bool running = false;          // a job is being carried out
    bool paused = false;
    std::thread thread;
};
Worker worker;

void RunWorker()
{
    // Below the main thread and the FTP server's: the worker runs while they wait (the main thread sleeps until each
    // vertical blank), and never takes the processor from a frame or a transfer for a picture's arithmetic.
    if (!xodk::runtime::threads::SetCurrentThreadPriority(xodk::runtime::threads::Priority::BELOW_NORMAL))
        xodk::debug::output::Print("dash: the title list's worker keeps the normal priority\n");
    for (;;) {
        Job job;
        {
            std::unique_lock lock(worker.lock);
            worker.wake.wait_for(lock, WORKER_WAIT, [] {
                return workerStopping.load() || (!worker.paused && !worker.jobs.empty());
            });
            if (workerStopping.load())
                return;
            if (worker.paused || worker.jobs.empty())
                continue;
            job = std::move(worker.jobs.front());
            worker.jobs.pop_front();
            worker.running = true;
        }
        JobResult result = RunJob(CONSOLE_DISK, job, &workerStopping);
        {
            std::lock_guard lock(worker.lock);
            worker.results.push_back(std::move(result));
            worker.running = false;
        }
        worker.idle.notify_all();
    }
}

std::mutex publishedLock;
std::string publishedReply = "200-Titles\r\n scan\tloading\t0\t0\r\n200 End\r\n";

}  // namespace

void StartWorker()
{
    if (worker.thread.joinable())
        return;
    workerStopping = false;
    worker.thread = std::thread(RunWorker);
}

void StopWorker()
{
    if (!worker.thread.joinable())
        return;
    {
        std::unique_lock lock(worker.lock);
        worker.jobs.clear();
        workerStopping = true;
        worker.wake.notify_all();
        // The job that runs ends at its next disk read's return; a worker that does not end in time is left to end by
        // itself (the title that follows starts either way).
        worker.idle.wait_for(lock, std::chrono::milliseconds(STOP_WAIT_MS), [] {
            return !worker.running;
        });
        if (worker.running) {
            worker.thread.detach();
            return;
        }
    }
    worker.thread.join();
    std::lock_guard lock(worker.lock);
    worker.results.clear();
}

void SubmitJob(Job &&job)
{
    {
        std::lock_guard lock(worker.lock);
        worker.jobs.push_back(std::move(job));
    }
    worker.wake.notify_one();
}

size_t CountWaitingJobs()
{
    std::lock_guard lock(worker.lock);
    return worker.jobs.size() + (worker.running ? 1 : 0);
}

bool TakeResult(JobResult *result)
{
    std::lock_guard lock(worker.lock);
    if (worker.results.empty())
        return false;
    *result = std::move(worker.results.front());
    worker.results.pop_front();
    return true;
}

void PauseWorker(bool paused)
{
    {
        std::lock_guard lock(worker.lock);
        if (worker.paused == paused)
            return;
        worker.paused = paused;
    }
    worker.wake.notify_one();
}

bool HoldWorker(uint32_t milliseconds)
{
    std::unique_lock lock(worker.lock);
    worker.paused = true;
    return worker.idle.wait_for(lock, std::chrono::milliseconds(milliseconds), [] {
        return !worker.running;
    });
}

void PublishReply(std::string &&reply)
{
    std::lock_guard lock(publishedLock);
    publishedReply = std::move(reply);
}

std::string GetPublishedReply()
{
    std::lock_guard lock(publishedLock);
    return publishedReply;
}

std::string ReadTitleName(const std::string &path)
{
    std::string certificateName = xodk::title::ReadTitleName(path.c_str());
    return certificateName.empty() ? GetFallbackName(path) : certificateName;
}

}  // namespace dash::titles
