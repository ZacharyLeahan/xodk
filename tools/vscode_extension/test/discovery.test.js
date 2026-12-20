// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

const test = require('node:test');
const assert = require('node:assert');
const path = require('path');
const { broadcastAddresses } = require(path.join(process.env.XODK_EXTENSION_OUT, 'discovery.js'));

const INTERFACES = {
    Ethernet: [{ family: 'IPv6', address: 'fe80::1', internal: false }, { family: 'IPv4', address: '169.254.1.2', internal: false }],
    'Wi-Fi': [{ family: 'IPv4', address: '192.168.1.5', internal: false }],
    Loopback: [{ family: 'IPv4', address: '127.0.0.1', internal: true }],
};

test('on Windows a scan broadcasts from each network adapter', () => {
    assert.deepStrictEqual(broadcastAddresses('win32', INTERFACES), ['169.254.1.2', '192.168.1.5']);
});

test('elsewhere one socket is enough', () => {
    assert.deepStrictEqual(broadcastAddresses('linux', INTERFACES), []);
});
