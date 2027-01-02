// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The course of a sign-in (online/logon/logon.h): what Start takes from the request and the console, the order of the
// steps and what each failure leads to. The steps themselves are in kerberos_exchanges.cpp (the requests to the
// Kerberos servers) and gateway_association.cpp (the key exchange and the established association).
//
//     the users' sign-in times the time is noted for each user on the hard disk, before anything is sent and
//                              whatever becomes of the sign-in: a console lists its accounts by it, the latest first
//     the machine account      the stored one, or a new one from the machine account server
//     the combined ticket      a fresh cached one, or one AS exchange a user and one for the machine, chained
//     the service ticket       a fresh cached one, or a TGS exchange; then one more for the services whose answer
//                              was "ask again"
//     the gateway              the key exchange with the gateway of the presence service
//
// A ticket found in the cache past the middle of its life is not used at first: new tickets are fetched, and the old
// one serves only when that fails. Once one ticket is fetched, no cached ticket after it is used.
//
// What takes long (the hard disk, a key exchange's arithmetic) is slow work: a step notes it with the step that waits
// for its outcome and returns; RunSlowWork does it, and FinishSlowWork lets the waiting step go on. A caller that
// defers it runs it without the lock it holds the Logon under, so the rule for RunSlowWork is strict: it reads and
// writes only what the sign-in's own steps touch (the request, the tickets, the machine account, the receive buffer,
// the exchanges' fields), and nothing that a datagram's handling, a packet's sending or the association's upkeep
// reads or writes. What it finds it leaves in the work's own fields, for the waiting step to apply.

#include "online/logon/logon.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace xodk::online::logon {

// --- Results

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::RUNNING:
        return "signing in";
    case Result::ESTABLISHED:
        return "signed in";
    case Result::SIGNED_OUT:
        return "signed out";
    case Result::INVALID_REQUEST:
        return "invalid sign-in request";
    case Result::NO_NETWORK:
        return "the network is not up";
    case Result::NO_GUEST_ACCESS:
        return "a guest without its sponsor";
    case Result::STORAGE_FAILED:
        return "the console's stored records could not be read or written";
    case Result::NAME_LOOKUP_TIMED_OUT:
        return "a server's name look-up timed out";
    case Result::NAME_LOOKUP_FAILED:
        return "a server's name has no address";
    case Result::MACHINE_REFUSED:
        return "the console has no credentials to ask for a machine account with";
    case Result::MACHINE_UNKNOWN:
        return "the service does not know this console or refused its keys";
    case Result::MACHINE_ACCOUNT_FAILED:
        return "the machine account request failed";
    case Result::MACHINE_ACCOUNT_TIMED_OUT:
        return "the machine account server did not answer";
    case Result::INVALID_USER:
        return "the service refuses a user";
    case Result::AUTHENTICATION_FAILED:
        return "the authentication request failed";
    case Result::AUTHENTICATION_TIMED_OUT:
        return "the authentication server did not answer";
    case Result::SERVICE_TICKET_FAILED:
        return "the service ticket request failed";
    case Result::SERVICE_TICKET_TIMED_OUT:
        return "the ticket-granting server did not answer";
    case Result::SERVICE_REFUSED:
        return "the service refused the sign-in";
    case Result::REQUEST_TOO_LARGE:
        return "a request does not fit a datagram";
    case Result::GATEWAY_UNREACHABLE:
        return "the security gateway did not answer";
    case Result::INTEGRITY_CHALLENGE:
        return "the gateway sent a console-integrity challenge, which is refused";
    case Result::OUT_OF_MEMORY:
        return "out of memory";
    case Result::TIMED_OUT:
        return "the sign-in timed out";
    case Result::CONNECTION_LOST:
        return "the connection to the service was lost";
    case Result::DUPLICATE_LOGON:
        return "a user signed in on another console";
    case Result::SERVERS_TOO_BUSY:
        return "the presence service is busy";
    case Result::PRESENCE_FAILED:
        return "the presence service did not take the users";
    case Result::CLOCK_SKEW:
        return "a server refuses the console's time";
    case Result::MACHINE_ACCOUNT_UNUSABLE:
        return "the service answers a user and not the console's machine account";
    case Result::MACHINE_ACCOUNT_PROVEN:
        return "the service took the console's machine account";
    }
    return "unknown";
}

const char *DescribeNATType(NATType type)
{
    switch (type) {
    case NATType::UNKNOWN:
        return "unknown";
    case NATType::OPEN:
        return "open";
    case NATType::MODERATE:
        return "moderate";
    case NATType::STRICT:
        return "strict";
    }
    return "unknown";
}

const char *DescribePhase(Phase phase)
{
    switch (phase) {
    case Phase::IDLE:
        return "idle";
    case Phase::STARTING:
        return "starting";
    case Phase::MACHINE_ACCOUNT:
        return "machine account";
    case Phase::MACHINE_ACCOUNT_SETTLING:
        return "machine account settling";
    case Phase::COMBINED_TICKET:
        return "combined ticket";
    case Phase::SERVICE_TICKET:
        return "service ticket";
    case Phase::GATEWAY_EXCHANGE:
        return "gateway key exchange";
    case Phase::ESTABLISHED:
        return "established";
    case Phase::FINISHED:
        return "finished";
    }
    return "unknown";
}

namespace {

// The code the service's own library gives a title for each result; its internal causes all read "cannot access
// service".
uint32_t GetCodeOf(Result result)
{
    switch (result) {
    case Result::RUNNING:
        return CODE_RUNNING;
    case Result::ESTABLISHED:
        return CODE_CONNECTION_ESTABLISHED;
    case Result::SIGNED_OUT:
        return CODE_SUCCESS;
    case Result::INVALID_REQUEST:
        return CODE_INVALID_ARGUMENT;
    case Result::NO_NETWORK:
        return CODE_NO_NETWORK_CONNECTION;
    case Result::NO_GUEST_ACCESS:
        return CODE_NO_GUEST_ACCESS;
    case Result::STORAGE_FAILED:
        return CODE_FAILED;
    case Result::INVALID_USER:
        return CODE_INVALID_USER;
    case Result::REQUEST_TOO_LARGE:
    case Result::OUT_OF_MEMORY:
        return CODE_OUT_OF_MEMORY;
    case Result::CONNECTION_LOST:
        return CODE_CONNECTION_LOST;
    case Result::DUPLICATE_LOGON:
        return CODE_KICKED_BY_DUPLICATE_LOGON;
    case Result::SERVERS_TOO_BUSY:
        return CODE_SERVERS_TOO_BUSY;
    default:
        return CODE_CANNOT_ACCESS_SERVICE;
    }
}

// The services a sign-in adds to the ones a title names.
struct ImpliedService {
    uint32_t requested;
    uint32_t implied;
};

constexpr ImpliedService IMPLIED_SERVICES[] = {
    {SERVICE_MATCHMAKING, SERVICE_NAT_DETECTION},
    {SERVICE_TEAMS, SERVICE_STRING},
    {SERVICE_MESSAGING, SERVICE_STRING},
    {SERVICE_MESSAGING, SERVICE_STORAGE},
    {SERVICE_STORAGE, SERVICE_STORAGE_BASE},
};

// One microsecond of a FILETIME, which counts 100 ns: the resolution of a time in a Kerberos message.
constexpr uint64_t FILETIME_PER_MICROSECOND = 10;

// The service library's internal codes, for GetDetailCode.
constexpr uint32_t DETAIL_OVERALL_TIMEOUT = 0x80151911;
constexpr uint32_t DETAIL_MACHINE_REFUSED = 0x80151905;

}  // namespace

// --- Starting and ending

Logon::Logon(const Interfaces &interfaces) : interfaces(interfaces) {}

void Logon::Reset()
{
    phase = Phase::IDLE;
    result = Result::SIGNED_OUT;
    serviceCode = 0;
    detailCode = 0;
    serverErrorCode = 0;
    lastSystemTime = 0;
    kerberosDatagramCount = 0;
    gatewayDatagramCount = 0;
    droppedResponseCount = 0;
    ignoredErrorCount = 0;
    ignoredErrorCode = 0;
    ignoredErrorTextBytes = 0;
    unreadableErrorCount = 0;
    clockSkewErrorCount = 0;
    clockCorrectionCount = 0;
    serverTimeRefused = false;
    machineAccountRecoveryTried = false;
    machineAccountRestored = false;
    machineAccountCreated = false;
    machineAccountOnly = false;
    isMachineCopyOnTrial = false;
    failedMachineAccounts = {};
    failedMachineAccountCount = 0;
    machineCopiesTried = 0;
    storedMachineDomain = {};
    unusableReplyCount = 0;
    unusableReplyType = 0;
    clockCorrectionSeconds = 0;
    hasMachineAccount = false;
    trustMachineAccount = true;
    users = {};
    chainPositions = {};
    chainUsers = {};
    userKeys = {};
    chainUserCount = 0;
    services = {};
    askAgain = {};
    serviceCount = 0;
    echoBytes = 0;
    chainIndex = 0;
    hasCombinedTicket = false;
    combinedFromCache = false;
    hasCombinedFallback = false;
    hasServiceTicket = {};
    hasServiceFallback = false;
    serviceFromCache = {};
    keptServiceTicketIgnored = false;
    keptCombinedTicketRefused = false;
    ticketServerAnswered = false;
    bandwidthLimit = 0;
    gatewayFailures = 0;
    hasAssociation = false;
    hasGatewayGroup = false;
    links = {};
    association = gateway::Association{};
    privateValue.fill(std::byte{0});
    pulseRequested = false;
    detectionState = DetectionState::IDLE;
    detectionAssociation = gateway::Association{};
    detectionValue.fill(std::byte{0});
    DropAwaitedWork();
}

Result Logon::Start(const Request &request, Milliseconds now)
{
    SignOut();
    Reset();
    currentTime = now;
    if (!interfaces.transport->IsNetworkReady()) {
        Fail(Result::NO_NETWORK, 0);
        return result;
    }
    identity = interfaces.console->ReadIdentity();
    title = interfaces.console->ReadTitleIdentity();
    if (request.title.has_value()) {
        title.titleId = request.title->titleId;
        title.titleVersion = request.title->titleVersion;
        title.gameRegion = request.title->gameRegion;
    }
    Result refusal = Result::INVALID_REQUEST;
    if (!PrepareUsers(request, &refusal) || !PrepareServices(request)) {
        Fail(refusal, 0);
        return result;
    }

    // The servers' names depend on the title's environment; an address looked up for the same name is kept.
    std::string_view environmentTag = title.environmentTag.data();
    for (size_t index = 0; index < hosts.size(); index++) {
        std::array<char, kerberos::HOST_NAME_BYTES> name = kerberos::FormatHostName(static_cast<kerberos::Server>(index), environmentTag);
        if (name != hosts[index].name) {
            hosts[index] = Host{};
            hosts[index].name = name;
        }
    }
    machineAccountOnly = request.machineAccountOnly;
    useCombinedCache = request.useTicketCache;
    useServiceCache = request.useTicketCache;
    allowCachedFallback = request.useTicketCache;
    overallDeadline = now + OVERALL_TIMEOUT;
    phase = Phase::STARTING;
    result = Result::RUNNING;
    return result;
}

// A step that waits for slow work's outcome takes no further step; what does not wait for it goes on.
Result Logon::Update(Milliseconds now)
{
    currentTime = now;
    if (work.step == Waiting::NONE)
        TakeStep(now);
    SettleSlowWork(now);
    return result;
}

void Logon::TakeStep(Milliseconds now)
{
    // A sign-in that the presence service ended keeps its association alive until the title signs out.
    if (phase == Phase::FINISHED && hasAssociation)
        UpdateAssociation(now);
    if (phase == Phase::IDLE || phase == Phase::FINISHED)
        return;
    if (phase != Phase::ESTABLISHED && now >= overallDeadline) {
        Fail(Result::TIMED_OUT, DETAIL_OVERALL_TIMEOUT);
        return;
    }
    switch (phase) {
    case Phase::STARTING:
        TakeFirstStep();
        break;
    case Phase::MACHINE_ACCOUNT:
    case Phase::COMBINED_TICKET:
    case Phase::SERVICE_TICKET:
        UpdateExchange(now);
        break;
    case Phase::MACHINE_ACCOUNT_SETTLING:
        if (now >= settledAt)
            EnterCombinedTicket();
        break;
    case Phase::GATEWAY_EXCHANGE:
        UpdateGatewayExchange(now);
        break;
    case Phase::ESTABLISHED:
        UpdateAssociation(now);
        break;
    case Phase::IDLE:
    case Phase::FINISHED:
        break;
    }
}

void Logon::SignOut()
{
    if (hasAssociation)
        DropAssociation(gateway::DELETE_REASON_CLOSED);
    CloseServiceLinks();
    phase = Phase::IDLE;
    result = Result::SIGNED_OUT;
    serviceCode = 0;
    DropAwaitedWork();
}

// The service's own client library leaves its kept tickets as they are when a sign-in fails, so that a console whose
// kept tickets the service can no longer open (its keys changed) fails the same way at every sign-in until the
// tickets age. XODK deletes the kept tickets that this sign-in found the service to refuse or ignore, so that the
// next sign-in starts from its first exchange: the kept combined ticket when the ticket-granting server answered a
// request made with it with an error, and the kept service ticket when its gateway did not answer the key exchange
// while the ticket-granting server did answer. A sign-in that got no answer from anybody keeps its tickets: the
// network may have been down. Only the entries this sign-in used are deleted; other users' and titles' stay.
void Logon::DropRefusedTickets()
{
    bool dropService = keptServiceTicketIgnored && ticketServerAnswered;
    if (keptCombinedTicketRefused) {
        work.dropCombinedEntry = true;
        work.combinedEntryKey = ticket_cache::MakeCombinedKey(combinedTicket.owners);
    }
    if (dropService) {
        work.dropServiceEntry = true;
        work.serviceEntryKey = ignoredServiceKey;
    }
    if (keptCombinedTicketRefused || dropService)
        NoteSlowWork(WORK_DELETE_REFUSED_TICKETS, Waiting::NONE);
    keptServiceTicketIgnored = false;
    keptCombinedTicketRefused = false;
    ticketServerAnswered = false;
}

void Logon::Fail(Result reason, uint32_t detail)
{
    if (phase != Phase::ESTABLISHED && phase != Phase::FINISHED && phase != Phase::IDLE)
        DropRefusedTickets();
    phase = Phase::FINISHED;
    result = reason;
    detailCode = detail;
    if (reason != Result::SERVICE_REFUSED)
        serviceCode = GetCodeOf(reason);
    privateValue.fill(std::byte{0});
    CloseServiceLinks();
    DropAwaitedWork();
}

// --- Slow work

void Logon::DeferSlowWork(bool defer)
{
    deferSlowWork = defer;
}

// Notes work for RunSlowWork, and the step that waits for its outcome (NONE for work nothing waits for). One step
// waits at a time: the sign-in goes on only from FinishSlowWork.
void Logon::NoteSlowWork(uint32_t actions, Waiting step)
{
    work.waiting |= actions;
    if (step != Waiting::NONE)
        work.step = step;
}

// The sign-in ended or starts anew: no step waits any more, and the work a step waited for is not taken up. Work that
// is running is finished by its caller and finds no step to go on with.
void Logon::DropAwaitedWork()
{
    work.step = Waiting::NONE;
    work.waiting &= WORK_WITHOUT_OUTCOME;
}

// Does the work that waits before the call returns, unless the caller runs it itself.
void Logon::SettleSlowWork(Milliseconds now)
{
    if (deferSlowWork)
        return;
    while (BeginSlowWork()) {
        RunSlowWork();
        FinishSlowWork(now);
    }
}

bool Logon::BeginSlowWork()
{
    if (work.waiting == 0)
        return false;
    work.running = work.waiting;
    work.waiting = 0;
    return true;
}

void Logon::RunSlowWork()
{
    std::string_view environmentTag = title.environmentTag.data();
    std::span<const keys::AccountKey> ownerKeys = std::span(userKeys).first(chainUserCount);
    ticket_cache::CacheStorage &storage = *interfaces.ticketCache;
    // A ticket or a time that cannot be written is fetched or noted again by a later sign-in.
    if ((work.running & WORK_DELETE_SERVICE_TICKETS) != 0)
        static_cast<void>(storage.DeleteCacheFile(ticket_cache::CacheKind::SERVICE_TICKET));
    if ((work.running & WORK_DELETE_REFUSED_TICKETS) != 0) {
        if (work.dropCombinedEntry)
            ticket_cache::DeleteTicket(storage, ticket_cache::CacheKind::COMBINED_TICKET, identity.hardDiskKey, work.combinedEntryKey);
        if (work.dropServiceEntry)
            ticket_cache::DeleteTicket(storage, ticket_cache::CacheKind::SERVICE_TICKET, identity.hardDiskKey, work.serviceEntryKey);
        work.dropCombinedEntry = false;
        work.dropServiceEntry = false;
    }
    if ((work.running & WORK_SAVE_MACHINE_ACCOUNT) != 0)
        work.machineAccountResult = ReplaceStoredMachineAccount(environmentTag, machineAccount);
    if ((work.running & WORK_NOTE_LOGON_TIMES) != 0) {
        static_cast<void>(ticket_cache::StoreLogonTimes(storage, identity.hardDiskKey, std::span(work.logonUserIds).first(work.logonUserCount),
                                                        work.systemTime));
    }
    if ((work.running & WORK_LOAD_MACHINE_ACCOUNT) != 0) {
        work.machineAccountResult = keys::LoadMachineAccount(*interfaces.console, environmentTag, identity.hardDiskKey, &machineAccount);
        RestoreMachineAccount(environmentTag);
    }
    if ((work.running & WORK_REMEMBER_MACHINE_ACCOUNT) != 0)
        RememberMachineAccount(environmentTag);
    if ((work.running & WORK_FIND_MACHINE_COPY) != 0)
        FindMachineCopy();
    if ((work.running & WORK_STORE_COMBINED_TICKET) != 0)
        static_cast<void>(ticket_cache::StoreCombinedTicket(storage, identity.hardDiskKey, ownerKeys, combinedTicket));
    if ((work.running & WORK_STORE_SERVICE_TICKET) != 0) {
        for (size_t group = 0; group < SERVICE_GROUPS; group++) {
            if ((work.serviceGroupsToStore & (1U << group)) != 0)
                static_cast<void>(ticket_cache::StoreServiceTicket(storage, identity.hardDiskKey, ownerKeys, serviceTickets[group]));
        }
        work.serviceGroupsToStore = 0;
    }
    // A ticket the cache holds goes where an older ticket waits to serve: the step that asked decides what it is.
    if ((work.running & WORK_LOOK_UP_COMBINED_TICKET) != 0) {
        work.lookup = ticket_cache::LookUpCombinedTicket(storage, identity.hardDiskKey, ownerKeys, combinedTicket.owners, work.systemTime,
                                                         &combinedFallback);
    }
    if ((work.running & WORK_LOOK_UP_SERVICE_TICKET) != 0) {
        ticket_cache::ServiceTicket wanted;
        work.lookup = ticket_cache::Lookup::MISSING;
        if (MakeServiceTicketKey(serviceGroup, &wanted))
            work.lookup = ticket_cache::LookUpServiceTicket(storage, identity.hardDiskKey, ownerKeys, wanted, work.systemTime, &serviceFallback);
    }
    if ((work.running & WORK_COMPUTE_PUBLIC_VALUE) != 0)
        work.hasPublicValue = gateway::ComputePublicValue(work.privateValue, &work.publicValue);
    if ((work.running & WORK_CHECK_RESPONSE) != 0)
        CheckDeferredResponse();
}

void Logon::FinishSlowWork(Milliseconds now)
{
    currentTime = now;
    work.running = 0;
    Waiting step = work.step;
    work.step = Waiting::NONE;
    // The work's keys are forgotten before the step goes on: it may note the next work with keys of its own.
    gateway::Association established = work.established;
    work.established = gateway::Association{};
    work.privateValue.fill(std::byte{0});
    switch (step) {
    case Waiting::NONE:
        break;
    case Waiting::FIRST_STEP:
        FinishFirstStep();
        break;
    case Waiting::MACHINE_ACCOUNT_SAVED:
        FinishAccountSave();
        break;
    case Waiting::MACHINE_COPY:
        FinishMachineCopy();
        break;
    case Waiting::COMBINED_TICKET_LOOKUP:
        FinishCombinedLookup();
        break;
    case Waiting::SERVICE_TICKET_LOOKUP:
        FinishServiceLookup();
        break;
    case Waiting::PUBLIC_VALUE:
        StartGatewayExchange();
        break;
    case Waiting::RESPONSE:
        ApplyGatewayResponse(work.responseResult, established, now);
        // A response that left the exchange where it was has been dropped; the step it interrupted goes on.
        if (phase == Phase::GATEWAY_EXCHANGE) {
            droppedResponseCount++;
            UpdateGatewayExchange(now);
        }
        break;
    case Waiting::DETECTION_PUBLIC_VALUE:
        StartDetectionExchange(now);
        break;
    case Waiting::OTHER_RESPONSE:
        if (work.linkGroup != SERVICE_GROUPS)
            ApplyLinkResponse(work.linkGroup, work.responseResult, established, now);
        else
            ApplyDetectionResponse(work.responseResult, established, now);
        UpdateAssociation(now);
        break;
    case Waiting::SERVICE_PUBLIC_VALUE:
        StartLinkExchange(work.linkGroup, now);
        break;
    }
}

// A step that fetches a ticket failed: a cached ticket past the middle of its life serves when there is one that has
// not expired, and the sign-in fails otherwise.
void Logon::FailStep(Result reason, uint32_t detail)
{
    uint64_t systemTime = interfaces.environment->GetSystemTime();
    if (phase == Phase::COMBINED_TICKET && hasCombinedFallback) {
        hasCombinedFallback = false;
        const kerberos::TicketGrant &grant = combinedFallback.grant;
        if (kerberos::ClassifyTicketAge(systemTime, grant.startTime, grant.endTime) != kerberos::TicketAge::EXPIRED) {
            combinedTicket = combinedFallback;
            FinishCombinedTicket(true);
            return;
        }
    }
    if (phase == Phase::SERVICE_TICKET && hasServiceFallback) {
        hasServiceFallback = false;
        const kerberos::TicketGrant &grant = serviceFallback.grant;
        if (kerberos::ClassifyTicketAge(systemTime, grant.startTime, grant.endTime) != kerberos::TicketAge::EXPIRED) {
            AdoptServiceTicket(serviceGroup, serviceFallback);
            serviceFromCache[serviceGroup] = true;
            FinishServiceTicket(true);
            return;
        }
    }
    Fail(reason, detail);
}

// --- The request

// Takes the ports' users: a guest needs its sponsor among them, one account signs in on one port only, and the
// distinct accounts in ascending order of their ids make the chain. False, with *refusal set, for a request that
// cannot be signed in.
bool Logon::PrepareUsers(const Request &request, Result *refusal)
{
    *refusal = Result::INVALID_REQUEST;
    for (size_t port = 0; port < PORT_COUNT; port++) {
        const keys::AccountRecord &account = request.users[port];
        if (account.userId == 0)
            continue;
        bool guest = (account.userFlags & USER_FLAG_GUEST_MASK) != 0;
        users[port].userId = account.userId;
        users[port].userFlags = guest ? account.userFlags | USER_FLAGS_OF_GUEST : account.userFlags;
        if (guest)
            continue;
        if (GetTextLength(account.gamertag) == 0 || GetTextLength(account.realm) == 0)
            return false;
        for (size_t known = 0; known < chainUserCount; known++) {
            if (chainUsers[known].userId == account.userId)
                return false;
        }
        chainUsers[chainUserCount] = account;
        chainUserCount++;
    }
    std::sort(chainUsers.begin(), chainUsers.begin() + chainUserCount, [](const keys::AccountRecord &first, const keys::AccountRecord &second) {
        return first.userId < second.userId;
    });
    for (size_t index = 0; index < chainUserCount; index++)
        userKeys[index] = chainUsers[index].key;
    for (size_t port = 0; port < PORT_COUNT; port++) {
        if (users[port].userId == 0)
            continue;
        size_t position = 0;
        while (position < chainUserCount && chainUsers[position].userId != users[port].userId)
            position++;
        if (position == chainUserCount) {
            *refusal = Result::NO_GUEST_ACCESS;
            return false;
        }
        chainPositions[port] = static_cast<uint8_t>(position);
    }
    return true;
}

// Takes the services: the title's without duplicates, the ones they imply, in ascending order. False for id 0, for
// more than sixteen, and for none at all.
bool Logon::PrepareServices(const Request &request)
{
    std::array<uint32_t, kerberos::MAX_REQUESTED_SERVICES> ids{};
    size_t count = 0;
    bool fits = true;
    auto add = [&ids, &count, &fits](uint32_t serviceId) {
        if (std::find(ids.begin(), ids.begin() + count, serviceId) != ids.begin() + count)
            return;
        if (count == ids.size()) {
            fits = false;
            return;
        }
        ids[count] = serviceId;
        count++;
    };
    for (uint32_t serviceId : request.serviceIds) {
        if (serviceId == 0)
            return false;
        add(serviceId);
    }
    if (chainUserCount > 0) {
        add(SERVICE_PRESENCE);
        add(SERVICE_MESSAGING);
    }
    // An implied service may imply another: the list is walked as it grows.
    for (size_t index = 0; index < count; index++) {
        for (const ImpliedService &rule : IMPLIED_SERVICES) {
            if (rule.requested == ids[index])
                add(rule.implied);
        }
    }
    if (!fits || count == 0)
        return false;
    std::sort(ids.begin(), ids.begin() + count);
    serviceCount = count;
    for (size_t index = 0; index < count; index++) {
        services[index] = ServiceInfo{};
        services[index].serviceId = ids[index];
        services[index].state = ServiceState::NOT_ANSWERED;
        services[index].code = CODE_SERVICE_TEMPORARILY_UNAVAILABLE;
    }
    return true;
}

// --- Times and random numbers

// The time for a request: never the same twice, because a server tells requests apart by it. A clock that has not
// moved since the last request gives a time one microsecond later.
uint64_t Logon::TakeTime()
{
    uint64_t time = interfaces.environment->GetSystemTime();
    if (time <= lastSystemTime)
        time = lastSystemTime + FILETIME_PER_MICROSECOND;
    lastSystemTime = time;
    return time;
}

uint32_t Logon::DrawNonce()
{
    std::array<std::byte, sizeof(uint32_t)> bytes;
    interfaces.environment->FillRandom(bytes);
    return ReadLittleEndian<uint32_t>(bytes, 0);
}

// --- The steps

// The first step of a sign-in is the hard disk's: the console's time is noted as the moment each user of the request
// that is not a guest started a sign-in, in the order of the ports, and the machine's account is read. A time that
// cannot be written leaves the accounts' order as it was and the sign-in as it is.
void Logon::TakeFirstStep()
{
    work.logonUserCount = 0;
    for (const UserInfo &user : users) {
        if (user.userId != 0 && (user.userFlags & USER_FLAG_GUEST_MASK) == 0) {
            work.logonUserIds[work.logonUserCount] = user.userId;
            work.logonUserCount++;
        }
    }
    work.systemTime = interfaces.environment->GetSystemTime();
    NoteSlowWork(WORK_NOTE_LOGON_TIMES | WORK_LOAD_MACHINE_ACCOUNT, Waiting::FIRST_STEP);
}

// A sector that is not a machine account means that the console has none; a disk that cannot be read ends the sign-in.
void Logon::FinishFirstStep()
{
    if (work.machineAccountResult == keys::Result::READ_FAILED) {
        Fail(Result::STORAGE_FAILED, CODE_FAILED);
        return;
    }
    hasMachineAccount = work.machineAccountResult == keys::Result::SUCCESS;
    machineAccountRestored = work.machineAccountRestored;
    if (hasMachineAccount)
        storedMachineDomain = machineAccount.domain;
    EnterMachineAccount();
}

// --- Machine accounts kept by service

keys::Result ReplaceStoredMachineAccount(keys::ConsoleAccess &console, ticket_cache::CacheStorage &storage, std::string_view environmentTag,
                                         const keys::ConsoleKey &hardDiskKey, const keys::AccountRecord &account)
{
    keys::AccountRecord displaced;
    bool hadOne = keys::LoadMachineAccount(console, environmentTag, hardDiskKey, &displaced) == keys::Result::SUCCESS;
    if (hadOne && ticket_cache::IsSameMachineAccount(displaced, account))
        return keys::Result::SUCCESS;
    if (hadOne) {
        ticket_cache::MachineAccountKey entryKey = ticket_cache::MakeUnassignedAccountKey(displaced, hardDiskKey);
        static_cast<void>(ticket_cache::StoreMachineAccount(storage, hardDiskKey, entryKey, displaced));
    }
    displaced = keys::AccountRecord{};
    return keys::SaveMachineAccount(console, environmentTag, hardDiskKey, account);
}

// The domain this sign-in's service is known by: the one in the account of the first user that signs in; empty for a
// sign-in without a user.
std::string_view Logon::GetServiceDomain() const
{
    if (chainUserCount == 0)
        return {};
    return std::string_view(chainUsers[0].domain.data(), GetTextLength(chainUsers[0].domain));
}

// Part of the first step's work, after the stored machine account was read. When its domain is not the users' (or
// the console holds none) and a copy is kept for the users' domain, the copy takes the stored account's place in the
// console's store, where other software on the console finds it too, and the sign-in uses it. A domain that differs
// is a hint and no refusal: a service may write one domain into its users' accounts and another into its machine
// accounts, and then the copy kept for it is the stored account and nothing is written.
void Logon::RestoreMachineAccount(std::string_view environmentTag)
{
    work.machineAccountRestored = false;
    std::string_view serviceDomain = GetServiceDomain();
    bool stored = work.machineAccountResult == keys::Result::SUCCESS;
    if (serviceDomain.empty() || work.machineAccountResult == keys::Result::READ_FAILED)
        return;
    std::string_view storedDomain(machineAccount.domain.data(), GetTextLength(machineAccount.domain));
    if (stored && ticket_cache::IsSameDomain(storedDomain, serviceDomain))
        return;
    keys::AccountRecord kept;
    if (!ticket_cache::FindMachineAccount(*interfaces.ticketCache, identity.hardDiskKey, ticket_cache::MakeServiceAccountKey(serviceDomain), &kept))
        return;
    if (stored && ticket_cache::IsSameMachineAccount(kept, machineAccount))
        return;
    if (ReplaceStoredMachineAccount(environmentTag, kept) != keys::Result::SUCCESS)
        return;
    machineAccount = kept;
    work.machineAccountResult = keys::Result::SUCCESS;
    work.machineAccountRestored = true;
}

keys::Result Logon::ReplaceStoredMachineAccount(std::string_view environmentTag, const keys::AccountRecord &account)
{
    return logon::ReplaceStoredMachineAccount(*interfaces.console, *interfaces.ticketCache, environmentTag, identity.hardDiskKey, account);
}

// The machine's exchange succeeded: the account is this service's. A kept copy on trial goes into the console's
// store and is no longer without a service; the account is kept for the service's domain, which writes nothing when
// it is kept already. A copy that cannot be written is written by a later sign-in.
void Logon::RememberMachineAccount(std::string_view environmentTag)
{
    if (work.rememberedIsCopy) {
        if (ReplaceStoredMachineAccount(environmentTag, machineAccount) != keys::Result::SUCCESS)
            return;
        ticket_cache::DeleteMachineAccount(*interfaces.ticketCache, identity.hardDiskKey,
                                           ticket_cache::MakeUnassignedAccountKey(machineAccount, identity.hardDiskKey));
        work.rememberedIsCopy = false;
    }
    std::string_view serviceDomain = GetServiceDomain();
    if (serviceDomain.empty())
        serviceDomain = std::string_view(machineAccount.domain.data(), GetTextLength(machineAccount.domain));
    if (serviceDomain.empty())
        return;
    static_cast<void>(ticket_cache::StoreMachineAccount(*interfaces.ticketCache, identity.hardDiskKey,
                                                        ticket_cache::MakeServiceAccountKey(serviceDomain), machineAccount));
}

// The first kept machine account without a service that this sign-in has not found to fail.
void Logon::FindMachineCopy()
{
    work.hasMachineCopy = false;
    std::array<keys::AccountRecord, ticket_cache::MACHINE_ACCOUNT_SLOTS> copies;
    size_t count = ticket_cache::ListUnassignedMachineAccounts(*interfaces.ticketCache, identity.hardDiskKey, copies);
    for (size_t index = 0; index < count && !work.hasMachineCopy; index++) {
        bool failed = false;
        for (size_t known = 0; known < failedMachineAccountCount; known++)
            failed = failed || ticket_cache::IsSameMachineAccount(copies[index], failedMachineAccounts[known]);
        if (!failed) {
            work.machineCopy = copies[index];
            work.hasMachineCopy = true;
        }
    }
    copies = {};
}

// The machine's exchange failed with the account in use, which may be another service's. The account is noted as
// failed, and the kept accounts without a service are looked through for one to try; when the trials are used up, the
// service is asked for a new account.
void Logon::TurnToAnotherMachineAccount()
{
    if (failedMachineAccountCount < failedMachineAccounts.size()) {
        failedMachineAccounts[failedMachineAccountCount] = machineAccount;
        failedMachineAccountCount++;
    }
    useCombinedCache = false;
    useServiceCache = false;
    hasCombinedFallback = false;
    if (machineCopiesTried < MACHINE_COPY_TRIALS) {
        NoteSlowWork(WORK_FIND_MACHINE_COPY, Waiting::MACHINE_COPY);
        return;
    }
    work.hasMachineCopy = false;
    FinishMachineCopy();
}

// A kept account to try runs the chain again in the stored account's place; the console's store takes it only when
// its exchange succeeds. Without one, the service is asked for a new account, once.
void Logon::FinishMachineCopy()
{
    if (work.hasMachineCopy) {
        machineAccount = work.machineCopy;
        work.machineCopy = keys::AccountRecord{};
        work.hasMachineCopy = false;
        hasMachineAccount = true;
        isMachineCopyOnTrial = true;
        machineCopiesTried++;
        EnterCombinedTicket();
        return;
    }
    // The new account takes the place of the stored one, whose other fields it keeps.
    if (isMachineCopyOnTrial && failedMachineAccountCount > 0)
        machineAccount = failedMachineAccounts[0];
    isMachineCopyOnTrial = false;
    trustMachineAccount = false;
    EnterMachineAccount();
}

void Logon::EnterMachineAccount()
{
    phase = Phase::MACHINE_ACCOUNT;
    if (trustMachineAccount && hasMachineAccount) {
        EnterCombinedTicket();
        return;
    }
    // A console without credentials of its own asks with a development kit's only for a title that names an
    // environment of its own; for the retail service it cannot sign in.
    if (!keys::HasRetailCredentials(identity) && title.environmentTag[0] == '\0') {
        Fail(Result::MACHINE_REFUSED, DETAIL_MACHINE_REFUSED);
        return;
    }
    firstCredentials = keys::SelectMachineCredentials(identity, interfaces.transport->GetEthernetAddress());
    BeginExchange(kerberos::Server::MACHINE_ACCOUNTS, MACHINE_ACCOUNT_TIMEOUT);
}

void Logon::EnterCombinedTicket()
{
    phase = Phase::COMBINED_TICKET;
    hasCombinedTicket = false;
    hasCombinedFallback = false;
    ticket_cache::TicketOwners owners;
    owners.machineId = machineAccount.userId;
    for (size_t index = 0; index < chainUserCount; index++)
        owners.userIds[index] = chainUsers[index].userId;
    combinedTicket = ticket_cache::CombinedTicket{};
    combinedTicket.owners = owners;

    if (useCombinedCache || allowCachedFallback) {
        work.systemTime = interfaces.environment->GetSystemTime();
        NoteSlowWork(WORK_LOOK_UP_COMBINED_TICKET, Waiting::COMBINED_TICKET_LOOKUP);
        return;
    }
    FetchCombinedTicket();
}

// The cache was asked for the combined ticket: a fresh one is used when the cache may be; one past the middle of its
// life waits to serve when a new one cannot be fetched. A fresh one that may not be used is no fallback: a sign-in
// that turned from the cache goes on with new tickets or fails.
void Logon::FinishCombinedLookup()
{
    if (work.lookup == ticket_cache::Lookup::FRESH && useCombinedCache) {
        combinedTicket = combinedFallback;
        FinishCombinedTicket(true);
        return;
    }
    hasCombinedFallback = work.lookup == ticket_cache::Lookup::AGEING && allowCachedFallback;
    FetchCombinedTicket();
}

// A new combined ticket is fetched, and with it new service tickets.
void Logon::FetchCombinedTicket()
{
    useCombinedCache = false;
    useServiceCache = false;
    chainIndex = 0;
    previousGrant = kerberos::TicketGrant{};
    BeginExchange(kerberos::Server::AUTHENTICATION, TICKET_TIMEOUT);
}

void Logon::FinishCombinedTicket(bool fromCache)
{
    hasCombinedTicket = true;
    combinedFromCache = fromCache;
    if (!fromCache) {
        // The new ticket takes the kept one's place in the cache: nothing of the kept one is left to delete.
        keptCombinedTicketRefused = false;
        // The machine's exchange succeeded: its account is this service's, and is kept for it.
        work.rememberedIsCopy = isMachineCopyOnTrial;
        isMachineCopyOnTrial = false;
        NoteSlowWork(WORK_STORE_COMBINED_TICKET | WORK_REMEMBER_MACHINE_ACCOUNT, Waiting::NONE);
    }
    // A request for the machine account alone ends here: the account is the service's.
    if (machineAccountOnly) {
        phase = Phase::FINISHED;
        result = Result::MACHINE_ACCOUNT_PROVEN;
        detailCode = 0;
        serviceCode = CODE_SUCCESS;
        DropAwaitedWork();
        return;
    }
    EnterServiceTicket(0);
}

// What a service ticket of this group is found by: the combined ticket's owners, the title, and the group's services
// (all of them, or those to ask for again). False when the group has no service or its list cannot be arranged.
bool Logon::MakeServiceTicketKey(size_t group, ticket_cache::ServiceTicket *wanted) const
{
    *wanted = ticket_cache::ServiceTicket{};
    wanted->owners = combinedTicket.owners;
    wanted->titleId = title.titleId;
    wanted->titleVersion = title.titleVersion;
    std::array<uint32_t, kerberos::MAX_REQUESTED_SERVICES> ids{};
    size_t count = 0;
    for (size_t index = 0; index < serviceCount; index++) {
        if (group == 0 || askAgain[index]) {
            ids[count] = services[index].serviceId;
            count++;
        }
    }
    wanted->serviceCount = static_cast<uint32_t>(count);
    return kerberos::ArrangeServiceList(std::span(ids).first(count), &wanted->services);
}

void Logon::EnterServiceTicket(size_t group)
{
    phase = Phase::SERVICE_TICKET;
    serviceGroup = group;
    hasServiceFallback = false;
    ticket_cache::ServiceTicket wanted;
    if (!MakeServiceTicketKey(group, &wanted)) {
        Fail(Result::INVALID_REQUEST, 0);
        return;
    }
    // A clock that was never set says nothing about a ticket's age.
    uint64_t systemTime = interfaces.environment->GetSystemTime();
    if ((useServiceCache || allowCachedFallback) && kerberos::IsClockSet(systemTime)) {
        work.systemTime = systemTime;
        NoteSlowWork(WORK_LOOK_UP_SERVICE_TICKET, Waiting::SERVICE_TICKET_LOOKUP);
        return;
    }
    FetchServiceTicket();
}

// The cache was asked for the group's service ticket, with the same rules as for the combined ticket.
void Logon::FinishServiceLookup()
{
    if (work.lookup == ticket_cache::Lookup::FRESH && useServiceCache) {
        AdoptServiceTicket(serviceGroup, serviceFallback);
        serviceFromCache[serviceGroup] = true;
        FinishServiceTicket(true);
        return;
    }
    hasServiceFallback = work.lookup == ticket_cache::Lookup::AGEING && allowCachedFallback;
    FetchServiceTicket();
}

void Logon::FetchServiceTicket()
{
    useServiceCache = false;
    BeginExchange(kerberos::Server::TICKET_GRANTING, TICKET_TIMEOUT);
}

ServiceInfo *Logon::FindService(uint32_t serviceId)
{
    for (size_t index = 0; index < serviceCount; index++) {
        if (services[index].serviceId == serviceId)
            return &services[index];
    }
    return nullptr;
}

// Takes a group's service ticket and what its reply said: each service's state, port and gateway, and with the first
// group the users' results and the bandwidth limit.
void Logon::AdoptServiceTicket(size_t group, const ticket_cache::ServiceTicket &ticket)
{
    serviceTickets[group] = ticket;
    hasServiceTicket[group] = true;
    for (size_t slot = 0; slot < kerberos::SERVICE_SLOTS; slot++) {
        bool extra = slot >= kerberos::FIRST_SERVICE_SLOTS;
        bool used = extra ? slot - kerberos::FIRST_SERVICE_SLOTS < ticket.services.extraCount : slot < ticket.services.firstCount;
        ServiceInfo *service = used ? FindService(ticket.services.ids[slot]) : nullptr;
        if (service == nullptr)
            continue;
        size_t index = static_cast<size_t>(service - services.data());
        uint32_t code = ticket.serviceResults[slot];
        askAgain[index] = false;
        service->code = code;
        service->port = 0;
        service->gatewayAddress = IPv4Address{};
        if (code == kerberos::SERVICE_GRANTED) {
            service->state = ServiceState::GRANTED;
            service->port = ticket.servicePorts[slot];
            service->gatewayAddress = ticket.gatewayAddress;
        } else if (kerberos::IsFailure(code)) {
            service->state = ServiceState::REFUSED;
        } else {
            // "Ask again", or a code no client knows: asked for once more after the first reply, unanswered after the
            // second.
            service->state = ServiceState::NOT_ANSWERED;
            service->code = CODE_SERVICE_TEMPORARILY_UNAVAILABLE;
            askAgain[index] = group == 0 && code == kerberos::SERVICE_ASK_AGAIN;
        }
    }
    if (group != 0)
        return;
    bandwidthLimit = ticket.bandwidth;
    bandwidthLimitCount++;
    for (size_t port = 0; port < PORT_COUNT; port++) {
        if (users[port].userId == 0)
            continue;
        users[port].userFlags |= ticket.userFlags[chainPositions[port]];
        users[port].code = ticket.userResults[chainPositions[port]];
    }
}

void Logon::FinishServiceTicket(bool fromCache)
{
    static_cast<void>(fromCache);
    bool anyToAskAgain = std::any_of(askAgain.begin(), askAgain.begin() + serviceCount, [](bool again) {
        return again;
    });
    if (serviceGroup == 0 && anyToAskAgain) {
        EnterServiceTicket(1);
        return;
    }
    EnterGateway();
}

// The group whose ticket granted the service, or SERVICE_GROUPS.
size_t Logon::FindGrantingGroup(uint32_t serviceId) const
{
    for (size_t group = 0; group < SERVICE_GROUPS; group++) {
        if (!hasServiceTicket[group])
            continue;
        size_t slot = kerberos::FindServiceSlot(serviceTickets[group].services, serviceId);
        if (slot != kerberos::SERVICE_SLOTS && serviceTickets[group].serviceResults[slot] == kerberos::SERVICE_GRANTED)
            return group;
    }
    return SERVICE_GROUPS;
}

// --- What a sign-in yields

Result Logon::GetResult() const
{
    return result;
}

Phase Logon::GetPhase() const
{
    return phase;
}

uint32_t Logon::GetServiceCode() const
{
    return result == Result::SERVICE_REFUSED ? serviceCode : GetCodeOf(result);
}

uint32_t Logon::GetDetailCode() const
{
    return detailCode;
}

int32_t Logon::GetServerErrorCode() const
{
    return serverErrorCode;
}

const std::array<UserInfo, PORT_COUNT> &Logon::GetUsers() const
{
    return users;
}

std::span<const ServiceInfo> Logon::GetServices() const
{
    return std::span(services).first(serviceCount);
}

ServiceInfo Logon::GetService(uint32_t serviceId) const
{
    for (const ServiceInfo &service : GetServices()) {
        if (service.serviceId == serviceId)
            return service;
    }
    return ServiceInfo{};
}

uint32_t Logon::GetBandwidthLimit() const
{
    return bandwidthLimit;
}

uint32_t Logon::GetBandwidthLimitCount() const
{
    return bandwidthLimitCount;
}

bool Logon::HasAssociation() const
{
    return hasAssociation;
}

const gateway::ConsoleDescription &Logon::GetConsoleDescription() const
{
    return association.console;
}

gateway::SecurityIndex Logon::GetSecureAddress() const
{
    return hasAssociation ? initiator.initiatorIndex : gateway::SecurityIndex{};
}

// The NAT type: a kept decision; else open, which is also what the type reads as while the decision runs.
NATType Logon::GetNATType() const
{
    if (!hasAssociation)
        return NATType::UNKNOWN;
    return decidedNATType != NATType::UNKNOWN ? decidedNATType : NATType::OPEN;
}

bool Logon::IsDecidingNATType() const
{
    return detectionState == DetectionState::EXCHANGE || detectionState == DetectionState::TESTING || work.step == Waiting::DETECTION_PUBLIC_VALUE;
}

void Logon::SetPacketHandler(PacketHandler *handler)
{
    packetHandler = handler;
}

void Logon::SetDatagramHandler(DatagramHandler *handler)
{
    datagramHandler = handler;
}

void Logon::SetPulseSource(PulseSource *source)
{
    pulseSource = source;
}

void Logon::RequestPulse()
{
    pulseRequested = true;
}

const keys::AccountRecord &Logon::GetAccount(size_t port) const
{
    static const keys::AccountRecord EMPTY_PORT;
    if (port >= PORT_COUNT || users[port].userId == 0)
        return EMPTY_PORT;
    return chainUsers[chainPositions[port]];
}

uint32_t Logon::GetIgnoredErrorCount() const
{
    return ignoredErrorCount;
}

int32_t Logon::GetIgnoredErrorCode() const
{
    return ignoredErrorCode;
}

std::span<const std::byte> Logon::GetIgnoredErrorText() const
{
    return std::span(ignoredErrorText).first(ignoredErrorTextBytes);
}

uint32_t Logon::GetLastRequestNonce() const
{
    return exchange.nonceCount > 0 ? exchange.nonces[exchange.nonceCount - 1] : 0;
}

uint32_t Logon::GetUnreadableErrorCount() const
{
    return unreadableErrorCount;
}

uint32_t Logon::GetClockSkewErrorCount() const
{
    return clockSkewErrorCount;
}

uint32_t Logon::GetClockCorrectionCount() const
{
    return clockCorrectionCount;
}

int64_t Logon::GetClockCorrectionSeconds() const
{
    return clockCorrectionSeconds;
}

bool Logon::WasServerTimeRefused() const
{
    return serverTimeRefused;
}

bool Logon::WasMachineAccountRecoveryTried() const
{
    return machineAccountRecoveryTried;
}

bool Logon::WasMachineAccountCreated() const
{
    return machineAccountCreated;
}

bool Logon::WasMachineAccountRestored() const
{
    return machineAccountRestored;
}

uint32_t Logon::GetMachineCopiesTried() const
{
    return machineCopiesTried;
}

std::string_view Logon::GetStoredMachineDomain() const
{
    return std::string_view(storedMachineDomain.data(), GetTextLength(storedMachineDomain));
}

uint32_t Logon::GetUnusableReplyCount() const
{
    return unusableReplyCount;
}

uint8_t Logon::GetUnusableReplyType() const
{
    return unusableReplyType;
}

uint64_t Logon::GetMachineId() const
{
    return hasMachineAccount ? machineAccount.userId : 0;
}

const keys::TitleIdentity &Logon::GetTitleIdentity() const
{
    return title;
}

IPv4Address Logon::GetLocalAddress() const
{
    return interfaces.transport->GetLocalAddress();
}

std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> Logon::GetEthernetAddress() const
{
    return interfaces.transport->GetEthernetAddress();
}

uint32_t Logon::GetDroppedResponseCount() const
{
    return droppedResponseCount;
}

Milliseconds Logon::GetOverallDeadline() const
{
    return overallDeadline;
}

uint32_t Logon::GetSentPacketCount() const
{
    return hasAssociation ? nextSequenceNumber - 1 : 0;
}

uint32_t Logon::GetKerberosDatagramCount() const
{
    return kerberosDatagramCount;
}

uint32_t Logon::GetGatewayDatagramCount() const
{
    return gatewayDatagramCount;
}

}  // namespace xodk::online::logon
