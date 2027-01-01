live_account
============

![screenshot](screenshot.png)

*A console registered with the service: its own account and the gamertags stored on it.*

What a dashboard does for Xbox Live before a title can sign anyone in, through `xodk::live`
([`docs/live.md`](../../../docs/live.md), "For a dashboard"): a title needs none of it. The left panel has the steps in
the order a new console takes them, each a page of fields typed on XODK UI's on-screen keyboard and one request:

| Action | Calls |
|---|---|
| Ask for a registration key | `StartRegistrationRequest` with an e-mail address; the service sends the key there |
| Register this console | `StartConsoleRegistration` with the registration key |
| Check the console's account | `StartConsoleAccountRequest`: the service confirms the stored account or gives the console one |
| Create a gamertag | `StartCheckGamertag` with the names the service suggests, then `StartCreateProfile` |
| Ask for a recovery key | `StartRecoveryKeyRequest` with the gamertag; the key goes to the account's e-mail address |
| Recover a gamertag | `StartConsoleRegistration` with the recovery key, then `StartRecoverProfile` with the same key |

The right panel shows the service, whether the console has keys to register (`GetConsoleCredentialsStatus`), the
console's own account and the stored gamertags with their service's domain; a gamertag is deleted there
(`DeleteStoredUser`). `live::Update` runs once a frame while a request runs, and B cancels it. Each end is told in
words: the result, the service's own code, and the seconds until it sends another key.

- **`account_requests.cpp`** starts the requests and words their ends.
- **`registration_service.cpp`** reads `live_account.ini`, which names the service: its DNS server, the paths of its
  registration interface, the public key the requests are sealed under, the form of its keys and what its codes mean.
  The file describes XODK Live; change it for a service of your own. The registration actions work only while the
  console's first DNS server is the one in the file.
- **`main.cpp`** is the screen and the buttons.

A pass code for a new gamertag is not offered: `NewProfile::passcode` takes one.

**Writes to the console:** the account check, a creation and a recovery store the console's own account in the
configuration sector, with a copy for each service under `E:\CACHE`. Creating and recovering store the gamertag's
account in one of the console's eight account slots, and deleting writes over it and clears its sign-in time, its
friends and mute lists and the kept sign-in tickets. The console's clock is set when the service reports it too far off.
Run it on a console whose accounts may change.

**Writes to the service:** a request for a key sends the e-mail address or the gamertag and makes the service send an
e-mail. A registration sends the console's serial number, hard-disk key, online key and Ethernet address, sealed under
the service's public key, and counts as one of the registration key's consoles: register only with a service you trust.
A created gamertag is an account at the service for good and uses the key once. Deleting a gamertag from the console
changes nothing at the service.

**Controls:** D-pad left and right pick the panel, up and down the row; A opens an action. On a page A types into a
field or presses a button, left and right change the suggested name, B closes it. X deletes the selected gamertag from
the console, after a question. BACK ends the title.

**Needs to run:** a console with keys to register (one whose kernel reports a development kit has none) whose DNS
servers are the service's: XODK Dash's XBOX LIVE tab sets them. A service without a registration interface still takes
the account check, a creation and a recovery. The rules for a Live title of your own:
[`agents/live.md`](../../../agents/live.md).

Written for XODK.
