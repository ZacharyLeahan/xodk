// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/live/profiles.hpp>: Xbox Live profiles for a dashboard. Creating an account at the service and
// storing it on the hard disk, recovering one onto this console and asking the service about a gamertag are each one
// request, stepped by xodk_live_update and ended with an XODK_LIVE_EVENT_PROFILE_REQUEST_DONE event. Each function calls
// its C++ twin. A structure filled with zeros is one with every field left out; a text that is NULL is empty.
//
//     xodk_live_new_profile profile = {0};
//     profile.gamertag = "Somebody";
//     xodk_live_result started = xodk_live_start_create_profile(&profile);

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

// --- Creating a profile

// What a new account is asked for with. Only the gamertag is needed here; which of the other fields a service wants is
// the service's to say. Texts are UTF-8 with a terminating zero, and every one is copied by the call that takes it.
typedef struct xodk_live_new_profile {
    const char *gamertag;  // 1 to 15 bytes, stored as typed; empty or NULL: a request that makes no profile

    // The pass code the stored profile asks for at each sign-in. It stays on the console.
    bool has_passcode;
    uint8_t passcode[XODK_LIVE_PASSCODE_INPUTS];  // xodk_live_passcode_input values, the first input first

    const char *voucher;  // a code the service takes at sign-up, up to 25 characters

    uint64_t birth_date;  // a FILETIME
    uint8_t country_id;   // the service's number for the country
    const char *first_name;           // up to 63 characters
    const char *last_name;            // up to 63
    const char *street1;              // up to 127
    const char *street2;              // up to 127
    const char *district;             // up to 127
    const char *city;                 // up to 63
    const char *state;                // up to 63
    const char *postal_code;          // up to 15
    const char *telephone_prefix;     // up to 11
    const char *telephone_number;     // up to 11
    const char *telephone_extension;  // up to 11
    const char *email;                // up to 128

    // Payment details.
    const char *card_holder;   // up to 63 characters
    const char *card_number;   // up to 23
    uint8_t card_type_id;      // the service's number for the kind of card
    uint64_t card_expiry;      // a FILETIME
    const char *bank_code;     // up to 63
    const char *branch_code;   // up to 63
    const char *check_digits;  // up to 63

    bool operator_offers;  // the person takes offers from the service's operator
    bool partner_offers;   // and from its partners
} xodk_live_new_profile;

// Starts creating an account and storing it as a profile of this console. XODK_LIVE_SUCCESS: under way. Nothing was
// started for XODK_LIVE_BUSY (a sign-in is under way or stands, or a profile request runs), XODK_LIVE_INVALID_ARGUMENT,
// XODK_LIVE_NO_FREE_SLOT (asked before the service is), XODK_LIVE_NO_NETWORK, XODK_LIVE_OUT_OF_MEMORY or
// XODK_LIVE_FAILED. Reads the disk.
xodk_live_result xodk_live_start_create_profile(const xodk_live_new_profile *profile);

// --- Recovering a profile

// What proves to the service that an account is the person's: its gamertag with details given when it was made.
typedef struct xodk_live_profile_recovery {
    const char *gamertag;  // 1 to 15 bytes; stored as typed

    // The pass code of the profile as this console stores it. The service neither gets nor gives one.
    bool has_passcode;
    uint8_t passcode[XODK_LIVE_PASSCODE_INPUTS];

    const char *telephone_prefix;     // up to 11 characters
    const char *telephone_number;     // up to 11
    const char *telephone_extension;  // up to 11
    const char *postal_code;          // up to 15
    const char *card_holder;          // up to 63
    const char *card_number;          // up to 23
} xodk_live_profile_recovery;

// Starts recovering an account onto this console, with the results of xodk_live_start_create_profile. When the service
// has answered with the account, the console's kept sign-in tickets are cleared.
xodk_live_result xodk_live_start_recover_profile(const xodk_live_profile_recovery *recovery);

// --- Asking about a gamertag

#define XODK_LIVE_MAX_GAMERTAG_NAMES 8
#define XODK_LIVE_GAMERTAG_NAME_BYTES 17  // a gamertag the service named, with its terminating zero

// Starts asking the service to reserve a gamertag for this console. The request's result is the service's answer;
// with XODK_LIVE_SUCCESS it may name gamertags (xodk_live_get_gamertag_names) and a code above zero
// (xodk_live_get_profile_service_code), whose meaning is the service's to say.
xodk_live_result xodk_live_start_check_gamertag(const char *gamertag, uint8_t country_id);

// --- A request's end

// XODK_LIVE_RUNNING while a profile request is under way, else how the last one ended: XODK_LIVE_SUCCESS;
// XODK_LIVE_SERVICE_FAILED (the service answered with a code of its own); XODK_LIVE_INVALID_REPLY (its reply was not
// understood); XODK_LIVE_SERVICE_UNREACHABLE, XODK_LIVE_SERVICE_NOT_GRANTED, XODK_LIVE_CONNECTION_LOST or
// XODK_LIVE_NO_NETWORK; XODK_LIVE_TIMED_OUT; XODK_LIVE_STORAGE_FAILED (the account is at the service and was not stored
// on the console); XODK_LIVE_CANCELLED.
xodk_live_result xodk_live_get_profile_request_result(void);

// The service's own code for the request that ended last: its failure code after XODK_LIVE_SERVICE_FAILED, a code
// above zero it added to a gamertag check, else 0.
uint32_t xodk_live_get_profile_service_code(void);

// The profile the last creation or recovery stored. False, with user all zeros, when the last request stored none.
bool xodk_live_get_new_profile(xodk_live_stored_user *user);

// The gamertags the last gamertag check was answered with, into names, which holds capacity of them; returns how many
// there are.
size_t xodk_live_get_gamertag_names(char (*names)[XODK_LIVE_GAMERTAG_NAME_BYTES], size_t capacity);

// Ends the profile request under way without an event: its result is XODK_LIVE_CANCELLED. A console account request
// (xodk_live_start_console_account_request) runs in a profile request's place, and is ended by this too.
void xodk_live_cancel_profile_request(void);

#ifdef __cplusplus
}
#endif
