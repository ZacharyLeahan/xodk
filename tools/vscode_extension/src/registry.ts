// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the XODK Consoles view knows, scan by scan: each console's latest answers with the time of the scan that heard
// them, and what follows from them now. A console's XODK Dash facts and dev builds count only while the dash answered
// the latest scan that reached the console (the dash answers only while it runs), so they go as soon as another title
// runs; a console not heard from greys ("not seen for N s"), and one found on the network drops out after a while. No
// VS Code here, so the unit tests run it (test/registry.test.js).

import { Answer, consoleMac, DashAnswer, DebuggerAnswer, FtpAnswer } from './answers';
import { Console, mergeAnswers } from './consoles';

// A console not heard from for this long is shown greyed; one found on the network is dropped after DROP_MS.
export const STALE_MS = 10_000;
export const DROP_MS = 60_000;

interface Heard<T> {
    answer: T;
    at: number;
}

// XODK Dash's title folders as `xodk console info` lists them (SITE TITLES): each with its titles, each title a folder
// with its XBEs, and the XBEs directly in the title folder, which are titles without a folder of their own.
export interface TitleXbe {
    path: string;
    name: string;
}

export interface Title {
    folder: string;
    xbes: TitleXbe[];
}

export interface TitleFolder {
    folder: string;
    deploy: boolean;
    titles: Title[];
    // The XBEs directly in the folder; absent from a dash that lists none.
    xbes?: TitleXbe[];
    // False when the dash cannot list the folder (no such drive or folder); absent from a dash that does not say.
    available?: boolean;
}

interface Entry {
    // The console as configured (xemu, added by hand) or as first found; its addresses for xemu and added ones.
    base: Console;
    dash?: Heard<DashAnswer>;
    debugger?: Heard<DebuggerAnswer>;
    ftp?: Heard<FtpAnswer>;
    // The times of the last two scans that reached it (older first), and of the latest one it answered.
    asked: [number, number];
    lastSeen?: number;
    // complete is false while the dash still reads its title folders: titleFolders is then what it has read so far.
    builds?: { names: string[]; deployFolder: string; titleFolders: TitleFolder[]; at: number; complete: boolean };
    // When the dash began answering this time (after a silence or a restart of a new build): titles listed before it
    // are someone else's.
    dashSince?: number;
    // A network console's name and addresses from its latest answers, for a kept console that went quiet.
    known?: { name?: string; debuggerAddress?: string; ftpAddress?: string };
}

// A console as the view shows it.
export interface ConsoleState extends Console {
    label: string;
    details: string[];
    stale: boolean;
    secondsSinceSeen?: number;
    dashAnswering: boolean;
    // OXOS's FTP server answered (a launcher without XODK Dash's facts), the debugger answered.
    ftpAnswering: boolean;
    debuggerAnswering: boolean;
    builds: string[];
    deployFolderShown?: string;
    titleFolders: TitleFolder[];
    // The titles were listed since the dash began answering this time: they are kept, not listed again every scan.
    titlesListed: boolean;
    // The dash still reads its title folders: the list holds what it has read so far, and is listed again at every
    // scan until it is complete.
    titlesLoading: boolean;
}

// The title folders of an older dash, which answers no SITE TITLES: its deploy folder with its builds' default.xbe.
export function titleFoldersOf(names: string[], deployFolder: string): TitleFolder[] {
    const join = (folder: string, name: string) => folder.endsWith('\\') ? `${folder}${name}` : `${folder}\\${name}`;
    return [{
        folder: deployFolder, deploy: true,
        titles: names.map((name) => ({ folder: join(deployFolder, name), xbes: [{ path: join(join(deployFolder, name), 'default.xbe'), name }] })),
    }];
}

// The running title's name: the debugger's title_name, XODK Dash when it answers, else from its path: the title ID of a
// path in TDATA, "the disc" for the DVD drive, else its folder's name.
// The drive letters the stock kernel's titles use for the hard disk's partitions and the DVD drive.
const DRIVE_LETTERS: Record<string, string> = {
    'harddisk0\\partition1': 'E', 'harddisk0\\partition2': 'C', 'harddisk0\\partition3': 'X', 'harddisk0\\partition4': 'Y',
    'harddisk0\\partition5': 'Z', 'harddisk0\\partition6': 'F', 'harddisk0\\partition7': 'G', 'cdrom0': 'D',
};

// A kernel path as a drive path: \Device\Harddisk0\Partition2\OXOS\apps\xodk_dash.xbe is C:\OXOS\apps\xodk_dash.xbe. A path
// on no drive letter stays as it came.
export function drivePath(path: string): string {
    const match = /^\\Device\\(Harddisk0\\Partition\d+|CdRom0)(\\.*)?$/i.exec(path);
    const letter = match ? DRIVE_LETTERS[match[1].toLowerCase()] : undefined;
    return letter ? `${letter}:${match![2] || '\\'}` : path;
}

export function titleNameFrom(debuggerAnswer: DebuggerAnswer | undefined, dashAnswering: boolean): string | undefined {
    if (dashAnswering) {
        return 'XODK Dash';
    }
    if (!debuggerAnswer) {
        return undefined;
    }
    if (debuggerAnswer.titleName) {
        return debuggerAnswer.titleName;
    }
    const path = debuggerAnswer.title;
    const inData = /\\TDATA\\([0-9A-Fa-f]{8})(\\|$)/i.exec(path);
    if (debuggerAnswer.titleId || inData) {
        return `title ${(debuggerAnswer.titleId ?? inData![1]).toUpperCase()}`;
    }
    if (path === '') {
        return undefined;
    }
    if (/\\CdRom\d\\/i.test(path)) {
        return 'the disc';
    }
    const folders = path.split('\\').filter((part) => part && !/\.xbe$/i.test(part));
    const folder = folders.pop();
    return folder && !/^\$/.test(folder) && !/^Partition\d+$/i.test(folder) ? folder : path.split('\\').pop();
}

function asked(entry: Entry, now: number): void {
    if (entry.asked[1] !== now) {
        entry.asked = [entry.asked[1], now];
    }
}

// The video mode as the debugger names it: "1080i (16:9)", "off", or unknown (no debugger, or an older one). The
// picture is 16:9 when the output says so or the console's widescreen setting is on: a 480p output never reports
// widescreen, though titles that follow the setting draw for a 16:9 screen.
function videoLine(answer: { video?: string; videoAspect?: string; widescreenSetting?: string } | undefined): string {
    if (!answer?.video) {
        return 'unknown';
    }
    if (answer.video === 'off' || !answer.videoAspect) {
        return answer.video;
    }
    return `${answer.video} (${answer.videoAspect === '16:9' || answer.widescreenSetting === 'on' ? '16:9' : '4:3'})`;
}

export class ConsoleRegistry {
    private readonly entries = new Map<string, Entry>();
    // Network consoles that stay listed while quiet (debugged over serial: the title holds the network card).
    private kept = new Set<string>();

    keep(ids: Set<string>): void {
        this.kept = ids;
    }

    // One scan's answers from the network (consoles found by the broadcast), heard at time now.
    observeNetwork(answers: Answer[], now: number): void {
        for (const answer of answers) {
            const key = consoleMac(answer.mac) || `ip:${answer.ip}`;
            const entry = this.entries.get(key) ?? { base: { id: key, name: answer.ip, source: 'network' }, asked: [now, now] };
            this.entries.set(key, entry);
            this.take(entry, answer, now);
        }
        // Network consoles that did not answer were asked too (the broadcast reaches them all).
        for (const entry of this.entries.values()) {
            if (entry.base.source === 'network') {
                asked(entry, now);
            }
        }
    }

    // One scan of a configured console (xemu, added by hand), asked directly: its answers (maybe none) at time now.
    observeConfigured(base: Console, answers: Answer[], now: number): void {
        const entry = this.entries.get(base.id) ?? { base, asked: [now, now] };
        entry.base = base;
        asked(entry, now);
        this.entries.set(base.id, entry);
        for (const answer of answers) {
            this.take(entry, answer, now);
        }
    }

    // Configured consoles no longer in the settings go.
    keepConfigured(ids: Set<string>): void {
        for (const [key, entry] of this.entries) {
            if (entry.base.source !== 'network' && !ids.has(key)) {
                this.entries.delete(key);
            }
        }
    }

    // The dash's dev builds and title folders as `xodk console info` listed them at time now (an older tool: its builds
    // only). complete is the tool's titlesComplete: false while the dash still reads its title folders (a tool or a dash
    // from before does not say, and its list is all there is).
    setBuilds(id: string, names: string[], deployFolder: string, now: number, titleFolders?: TitleFolder[], complete = true): void {
        const entry = this.entries.get(id);
        if (entry) {
            entry.builds = { names, deployFolder, titleFolders: titleFolders ?? titleFoldersOf(names, deployFolder), at: now, complete };
        }
    }

    private take(entry: Entry, answer: Answer, now: number): void {
        entry.lastSeen = now;
        if (answer.kind === 'dash') {
            const previous = entry.dash;
            if (!previous || now - previous.at > STALE_MS || previous.answer.facts.build !== answer.facts.build) {
                entry.dashSince = now;
            }
            entry.dash = { answer, at: now };
        } else if (answer.kind === 'debugger') {
            entry.debugger = { answer, at: now };
        } else {
            entry.ftp = { answer, at: now };
        }
    }

    // Each console as it is at time now; network consoles not heard from for DROP_MS are gone.
    consoles(now: number): ConsoleState[] {
        for (const [key, entry] of this.entries) {
            if (entry.base.source === 'network' && !this.kept.has(key) && now - (entry.lastSeen ?? 0) > DROP_MS) {
                this.entries.delete(key);
            }
        }
        return [...this.entries.values()].map((entry) => this.state(entry, now));
    }

    private state(entry: Entry, now: number): ConsoleState {
        // An answer counts when it came in one of the last two scans that reached the console (one lost datagram does not
        // blank it).
        const current = <T>(heard: Heard<T> | undefined) => heard !== undefined && heard.at >= entry.asked[0] ? heard.answer : undefined;
        const debuggerAnswer = current(entry.debugger);
        // A launcher (XODK Dash, or the FTP server it also answers as) heard before the debugger last named a title has
        // been replaced by that title.
        const replaced = (heard: Heard<unknown> | undefined) => entry.debugger !== undefined && heard !== undefined && entry.debugger.at > heard.at
            && Boolean(debuggerAnswer?.title);
        const dash = replaced(entry.dash) ? undefined : current(entry.dash);
        const ftp = replaced(entry.ftp) ? undefined : current(entry.ftp);
        const dashAnswering = dash !== undefined;
        const merged = mergeAnswers([dash, debuggerAnswer, ftp].filter((answer): answer is Answer => answer !== undefined)
            .map((answer) => ({ ...answer, mac: answer.mac || '00:00:00:00:00:00' })))[0];
        const base = entry.base;
        if (merged) {
            entry.known = { name: merged.name, debuggerAddress: merged.debuggerAddress, ftpAddress: merged.ftpAddress ?? entry.known?.ftpAddress };
        }
        const known = this.kept.has(base.id) ? entry.known : undefined;
        const console: Console = {
            ...base,
            name: base.source === 'network' ? (merged?.name ?? known?.name ?? base.name) : base.name,
            ip: base.ip ?? merged?.ip,
            debuggerAddress: base.source === 'network' ? merged?.debuggerAddress ?? known?.debuggerAddress ?? base.debuggerAddress : base.debuggerAddress,
            ftpAddress: base.source === 'network' ? merged?.ftpAddress ?? known?.ftpAddress
                : base.source === 'manual' ? merged?.ftpAddress ?? base.ftpAddress : base.ftpAddress,
            debuggerState: merged?.debuggerState,
            kernel: merged?.kernel ?? entry.debugger?.answer.kernel ?? entry.dash?.answer.facts.kernel,
            deployFolder: dashAnswering ? dash!.facts.dev_folder : undefined,
            running: undefined,
        };
        const titleName = titleNameFrom(debuggerAnswer, dashAnswering) ?? (ftp ? "OXOS's FTP server" : undefined);
        const location = debuggerAnswer?.title || (dashAnswering ? 'XODK Dash' : ftp ? "OXOS's FTP server" : undefined);
        console.running = titleName;
        const debuggerLine = debuggerAnswer
            ? `Debugger: LAN (${debuggerAnswer.ip})`
            : dashAnswering && dash!.facts.debugger && dash!.facts.debugger !== 'none' && console.debuggerAddress
                ? `Debugger: LAN (${console.debuggerAddress.replace(/:\d+$/, '')})`
                : 'Debugger: Not Connected';
        // The launcher's FTP server answers only while XODK Dash (or OXOS's FTP server) runs; port 21 goes unsaid.
        const ftpLine = (dashAnswering || ftp !== undefined) && console.ftpAddress
            ? `FTP: ${console.ftpAddress.replace(/:21$/, '')}`
            : 'FTP: Not Running';
        const seen = entry.lastSeen;
        const secondsSinceSeen = seen === undefined ? undefined : Math.round((now - seen) / 1000);
        const stale = seen === undefined || now - seen > STALE_MS;
        const listed = dashAnswering && entry.builds && entry.builds.at >= (entry.dashSince ?? 0) ? entry.builds : undefined;
        const builds = listed ? listed.names : [];
        return {
            ...console,
            label: titleName ? `${console.name} (${titleName})` : console.name,
            details: [`Active: ${titleName ?? 'unknown'}`, `Video: ${videoLine(debuggerAnswer)}`, `Location: ${location !== undefined ? drivePath(location) : 'unknown'}`, debuggerLine, ftpLine,
                `Kernel: ${console.kernel || 'unknown'}`],
            stale,
            secondsSinceSeen,
            dashAnswering,
            ftpAnswering: ftp !== undefined,
            debuggerAnswering: debuggerAnswer !== undefined,
            builds,
            deployFolderShown: dashAnswering ? entry.builds?.deployFolder ?? console.deployFolder : undefined,
            titleFolders: listed ? listed.titleFolders : [],
            titlesListed: listed !== undefined,
            titlesLoading: listed !== undefined && !listed.complete,
        };
    }
}
