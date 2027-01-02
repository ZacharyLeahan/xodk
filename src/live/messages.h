// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/live/messages.hpp>: a signed-in user's text messages and inbox. Each function calls its C++ twin
// and names the controller port of the user it is for; every one is called from the thread that calls xodk_live_update.
//
//     xodk_live_result watching = xodk_live_watch_messages(0);
//     ...on XODK_LIVE_EVENT_MESSAGES_CHANGED:
//     xodk_live_message messages[XODK_LIVE_MAX_MESSAGES];
//     size_t count = xodk_live_get_messages(0, messages, XODK_LIVE_MAX_MESSAGES);
//
// A user's own requests run one at a time for each user: a call that answers XODK_LIVE_SUCCESS has started one or found
// nothing to do, and XODK_LIVE_EVENT_MESSAGES_REQUEST_DONE and xodk_live_get_messages_request_result say how one ended.

#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif
#include <xodk/live/live.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XODK_LIVE_MAX_MESSAGES 125
#define XODK_LIVE_MAX_MESSAGE_RECIPIENTS 100
// The longest text of a message, in UTF-16 units, and the room any takes as UTF-8 with its terminating zero.
#define XODK_LIVE_MAX_MESSAGE_TEXT_UNITS 255
#define XODK_LIVE_MESSAGE_TEXT_BYTES 766

typedef enum xodk_live_message_kind {
    XODK_LIVE_MESSAGE_TITLE,           // a title's own: a text message is one, as has_text says
    XODK_LIVE_MESSAGE_FRIEND_REQUEST,  // the sender asked to be friends
    XODK_LIVE_MESSAGE_INVITE,          // the sender invited the user to a session of title_id
    XODK_LIVE_MESSAGE_OTHER,           // the service's own, a team's or a competition's
} xodk_live_message_kind;

// What the inbox says of a message; its text is fetched on its own (xodk_live_start_read_message_text).
typedef struct xodk_live_message {
    uint32_t id;
    uint8_t kind;        // an xodk_live_message_kind
    uint64_t sender;
    char gamertag[XODK_LIVE_GAMERTAG_BYTES];  // the sender's
    uint32_t title_id;   // the title that sent it
    uint64_t sent_time;  // 100 ns since 1601, UTC
    bool has_text;
    bool has_voice;
    bool read;           // marked as read, by this title or another
} xodk_live_message;

// Starts keeping the inbox of the user on a port current; XODK_LIVE_EVENT_MESSAGES_CHANGED says when to read it again.
xodk_live_result xodk_live_watch_messages(int port);
// Stops fetching. The inbox stays as it was read last.
void xodk_live_stop_watching_messages(int port);
// The inbox as last fetched, the newest message first; returns how many were written.
size_t xodk_live_get_messages(int port, xodk_live_message *messages, size_t capacity);
// Whether the inbox could be fetched: XODK_LIVE_RUNNING, XODK_LIVE_SUCCESS, or why the last fetch failed.
xodk_live_result xodk_live_get_inbox_result(int port);

// Sends a text (UTF-8, with its terminating zero) to 1 to XODK_LIVE_MAX_MESSAGE_RECIPIENTS users.
xodk_live_result xodk_live_send_text_message(int port, const uint64_t *recipients, size_t recipient_count, const char *text);
// What became of the user's last send for the recipient at index in its list.
xodk_live_result xodk_live_get_message_send_result(int port, size_t index);

// Fetches a message's text.
xodk_live_result xodk_live_start_read_message_text(int port, uint32_t message);
// The text fetched last, when it is this message's, with a terminating zero; cut when capacity is below
// XODK_LIVE_MESSAGE_TEXT_BYTES.
bool xodk_live_get_message_text(int port, uint32_t message, char *text, size_t capacity);

// Marks a message as read, and takes one out of the inbox, both for every title.
xodk_live_result xodk_live_mark_message_read(int port, uint32_t message);
xodk_live_result xodk_live_delete_message(int port, uint32_t message);
// XODK_LIVE_RUNNING, XODK_LIVE_SUCCESS, or why the user's last request failed.
xodk_live_result xodk_live_get_messages_request_result(int port);

#ifdef __cplusplus
}
#endif
