// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Finding consoles: the broadcast scan on UDP 2161 and the xemu folders' status files.

import * as dgram from 'dgram';
import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';
import { Answer, DISCOVERY_PORT, DISCOVERY_QUESTIONS, parseAnswer } from './answers';
import { Console, XemuStatus, xemuConsole } from './consoles';

// The addresses to broadcast from besides any: on Windows each of this PC's own IPv4 addresses, as Windows sends a broadcast
// to 255.255.255.255 through one network adapter only, the one with the lowest metric, which can be a virtual one or an
// unplugged Ethernet port while the console is on Wi-Fi.
export function broadcastAddresses(platform: string = process.platform, interfaces = os.networkInterfaces()): string[] {
    if (platform !== 'win32') {
        return [];
    }
    const own = Object.values(interfaces).flatMap((addresses) => addresses ?? []);
    return [...new Set(own.filter((entry) => entry.family === 'IPv4' && !entry.internal).map((entry) => entry.address))];
}

// Asks the three questions (the limited broadcast 255.255.255.255, which OXOS's debugger answers and a subnet broadcast
// does not reach, and each HOST:PORT in direct) and collects the answers for milliseconds, each with where it came from.
export function scanNetwork(milliseconds: number, direct: string[] = []): Promise<Array<{ answer: Answer; from: string }>> {
    return new Promise((resolve) => {
        const answers: Array<{ answer: Answer; from: string }> = [];
        const heard = new Set<string>();
        const socket = dgram.createSocket('udp4');
        const others = broadcastAddresses().map((address) => ({ address, socket: dgram.createSocket('udp4') }));
        let finished = false;
        const finish = () => {
            if (finished) {
                return;
            }
            finished = true;
            socket.close();
            for (const other of others) {
                other.socket.close();
            }
            resolve(answers);
        };
        const hear = (message: Buffer, sender: dgram.RemoteInfo) => {
            const text = message.toString('latin1');
            const from = `${sender.address}:${sender.port}`;
            // Two adapters on one network bring the same console's answer twice.
            if (heard.has(`${from} ${text}`)) {
                return;
            }
            heard.add(`${from} ${text}`);
            const answer = parseAnswer(text, sender.address);
            if (answer) {
                answers.push({ answer, from });
            }
        };
        socket.on('error', finish);
        socket.on('message', hear);
        for (const other of others) {
            // An adapter that cannot broadcast (or went away) does not end the scan.
            other.socket.on('error', () => undefined);
            other.socket.on('message', hear);
            other.socket.bind(0, other.address, () => {
                other.socket.setBroadcast(true);
                for (const question of DISCOVERY_QUESTIONS) {
                    other.socket.send(question, DISCOVERY_PORT, '255.255.255.255');
                }
            });
        }
        socket.bind(0, () => {
            socket.setBroadcast(true);
            for (const question of DISCOVERY_QUESTIONS) {
                socket.send(question, DISCOVERY_PORT, '255.255.255.255');
                for (const address of direct) {
                    const [host, port] = [address.replace(/:\d+$/, ''), Number(address.split(':').pop())];
                    socket.send(question, port || DISCOVERY_PORT, host === 'localhost' ? '127.0.0.1' : host);
                }
            }
            setTimeout(finish, milliseconds);
        });
    });
}

function processAlive(pid: number): boolean {
    try {
        process.kill(pid, 0);
        return true;
    } catch {
        return false;
    }
}

// An xemu folder: one `xodk xemu setup` made (running or not), or one whose run/status.json describes an xemu that runs
// (started by other tools, with their own BIOS); undefined otherwise.
export function readXemuFolder(folder: string): Console | undefined {
    const resolved = folder.startsWith('~') ? path.join(process.env.HOME ?? '', folder.slice(1)) : folder;
    let status: XemuStatus | undefined;
    try {
        status = JSON.parse(fs.readFileSync(path.join(resolved, 'run', 'status.json'), 'utf8')) as XemuStatus;
    } catch {
        status = undefined;
    }
    const alive = status !== undefined && typeof status.pid === 'number' && processAlive(status.pid);
    if (!alive && !fs.existsSync(path.join(resolved, 'bios.bin'))) {
        return undefined;
    }
    return xemuConsole(resolved, status, alive);
}
