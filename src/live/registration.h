// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/live/registration.hpp>: a service's sealed registration interface, for a dashboard. A request
// for a registration, a request for a recovery key and the console's registration are each one HTTP request whose
// body is sealed under the service's RSA public key; each is stepped by xodk_live_update and ends with an
// XODK_LIVE_EVENT_REGISTRATION_REQUEST_DONE event, and one of the three runs at a time. Each function calls its C++
// twin. Texts end with a zero; a text that is NULL is empty.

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

#define XODK_LIVE_MAX_REGISTRATION_TEXT_BYTES 128

// Where a request goes, and whom it is sealed for.
typedef struct xodk_live_registration_service {
    const char *host;        // the service's host: a name or an IPv4 address in text
    uint16_t port;
    const char *path;        // the request's path, from its slash on
    const void *public_key;  // the service's RSA public key of 2048 bits: DER, or PEM text
    size_t public_key_size;
} xodk_live_registration_service;

// Whether this console has credentials of its own to register, and when not, why.
typedef enum xodk_live_console_credentials {
    XODK_LIVE_CONSOLE_CREDENTIALS_OK,
    XODK_LIVE_CONSOLE_DEVELOPMENT_KIT,           // the kernel reports a development kit
    XODK_LIVE_CONSOLE_EEPROM_UNREADABLE,         // neither the serial number nor the online key could be read
    XODK_LIVE_CONSOLE_SERIAL_NUMBER_UNREADABLE,
    XODK_LIVE_CONSOLE_SERIAL_NUMBER_NOT_DIGITS,  // the serial number is not twelve digits
    XODK_LIVE_CONSOLE_ONLINE_KEY_UNREADABLE,
} xodk_live_console_credentials;

const char *xodk_live_describe_console_credentials(xodk_live_console_credentials credentials);

// The console's credentials as xodk_live_start_console_registration finds them; no part of a key is in it.
typedef struct xodk_live_console_credentials_status {
    uint8_t credentials;                // an xodk_live_console_credentials
    uint32_t kernel_status;             // the kernel's status of the read that failed, else 0
    uint8_t serial_number_characters;   // how many characters the serial number has: 0 to 12
    bool serial_number_has_non_digits;
    bool hard_disk_key_is_zero;         // the hard-disk key is all zeros (an unlocked disk): no obstacle
} xodk_live_console_credentials_status;

void xodk_live_get_console_credentials_status(xodk_live_console_credentials_status *status);

// Asks the service for a registration with an e-mail address of 1 to XODK_LIVE_MAX_REGISTRATION_TEXT_BYTES bytes.
xodk_live_result xodk_live_start_registration_request(const xodk_live_registration_service *service, const char *email);

// Asks the service to send the recovery key of the account with this gamertag (1 to 15 bytes).
xodk_live_result xodk_live_start_recovery_key_request(const xodk_live_registration_service *service, const char *gamertag);

// Tells the service the console's keys, with a registration key, or a gamertag and its recovery key; each may be NULL.
// XODK_LIVE_NO_CONSOLE_CREDENTIALS, with nothing sent, for a development kit or a console without a serial number of
// twelve digits or an online key.
xodk_live_result xodk_live_start_console_registration(const xodk_live_registration_service *service, const char *registration_key,
                                                      const char *gamertag, const char *recovery_key);

// XODK_LIVE_RUNNING while a request is under way, else how the last one ended: XODK_LIVE_SUCCESS (status 200),
// XODK_LIVE_KEY_REFUSED (403), XODK_LIVE_CONSOLE_KEYS_REFUSED (401), XODK_LIVE_THROTTLED (429),
// XODK_LIVE_FIELD_REFUSED (422), XODK_LIVE_SERVICE_FAILED (any other status), XODK_LIVE_INVALID_REPLY,
// XODK_LIVE_SERVICE_UNREACHABLE, XODK_LIVE_CONNECTION_LOST, XODK_LIVE_TIMED_OUT or XODK_LIVE_CANCELLED.
xodk_live_result xodk_live_get_registration_request_result(void);

// The HTTP status the service answered the last request with; 0 when it got no reply.
uint32_t xodk_live_get_registration_request_status(void);

// What the service did with a request for a registration, from its reply's body. A service need not say: UNKNOWN is
// no failure.
typedef enum xodk_live_registration_outcome {
    XODK_LIVE_REGISTRATION_OUTCOME_UNKNOWN,               // the reply does not say; also for the other two requests
    XODK_LIVE_REGISTRATION_OUTCOME_KEY_SENT,              // a new registration: its key is on its way
    XODK_LIVE_REGISTRATION_OUTCOME_KEY_SENT_AGAIN,        // a new key is on its way; the key sent before no longer works
    XODK_LIVE_REGISTRATION_OUTCOME_WAITING_FOR_APPROVAL,  // recorded: a key is sent once the service's operator approved
    XODK_LIVE_REGISTRATION_OUTCOME_TOO_SOON,              // XODK_LIVE_THROTTLED because a key was sent moments ago
} xodk_live_registration_outcome;

const char *xodk_live_describe_registration_outcome(xodk_live_registration_outcome outcome);

// The outcome of the last request.
xodk_live_registration_outcome xodk_live_get_registration_request_outcome(void);

// For XODK_LIVE_REGISTRATION_OUTCOME_TOO_SOON, the seconds to wait before the next request, at most
// XODK_LIVE_MAX_REGISTRATION_RETRY_SECONDS; 0 when the service named none, and for every other outcome.
#define XODK_LIVE_MAX_REGISTRATION_RETRY_SECONDS 3600
uint32_t xodk_live_get_registration_retry_seconds(void);

// Ends the request under way without an event: its result is XODK_LIVE_CANCELLED.
void xodk_live_cancel_registration_request(void);

#ifdef __cplusplus
}
#endif
